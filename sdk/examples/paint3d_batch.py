"""Windows batch driver for the installed Shaderixel CLI. See Paint3DBatch.md."""
import argparse
import hashlib
import html
import math
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import time


def installation():
    app_id = 'mrmybal.shaderixel'
    local = Path(os.environ['LOCALAPPDATA'])
    central = local/'CyInstaller'/'apps'/app_id/'receipt.json'
    root = Path(json.loads(central.read_text('utf-8-sig'))['install_dir']) if central.is_file() else local/'Programs'/'Shaderixel'
    receipt = json.loads((root/'_cyinstall'/'app-install.json').read_text('utf-8-sig'))
    if not root.is_absolute() or receipt['app_id'] != app_id or Path(receipt['install_dir']).resolve() != root.resolve():
        raise ValueError('Installation Shaderixel incohérente')
    version = json.loads(subprocess.check_output([str(root/'ShaderixelCli.exe'),'version'],timeout=10))
    if version.get('paint3dBatch') != 1 or version.get('paint3dRecipes') != 1:
        raise RuntimeError('Cette installation ne dispose pas encore du traitement isolé Paint 3D.')
    return root.resolve()


class Worker:
    """A private PID and state directory. No fallback to the current editor."""
    def __init__(self, app, profile):
        self.cli = app/'ShaderixelCli.exe'
        self.state = profile/'state'
        self.env = dict(os.environ, SHADERIXEL_BATCH_PROFILE=str(profile),
                        SHADERIXEL_LINK_DISABLE='1', SHADERIXEL_MCP_STATE_DIR=str(self.state))
        (profile/'batch-worker.json').write_text('{}', encoding='utf-8')
        (profile/'config').mkdir()
        settings = {'updates': {'checkAtStartup': False}, 'ai': {'mcpProfile':'free'}}
        (profile/'config'/'shaderixel_settings.json').write_text(json.dumps(settings),encoding='utf-8')
        self.process = subprocess.Popen([str(app/'Shaderixel.exe'),'--mcp'],cwd=profile,env=self.env)
        self.descriptor = self.state/f'instance-{self.process.pid}.json'

    def close(self):
        if self.process.poll() is None:
            self.process.terminate()
        self.process.wait(timeout=20)

    def invoke(self, op, **args):
        if op == 'download':
            command = [op,args['uri'],str(args['file'])]
        else:
            command = ['invoke',op,'-']
        while True:
            remaining = self.deadline - time.monotonic()
            if remaining <= 0 or self.process.poll() is not None:
                raise RuntimeError(f'{op} : délai dépassé ou éditeur arrêté')
            result = subprocess.run([str(self.cli),'--instance',str(self.process.pid),*command],
                                    env=self.env,capture_output=True,text=True,encoding='utf-8',
                                    input=json.dumps(args,default=str),timeout=remaining)
            if not result.returncode:
                break
            message = result.stderr or result.stdout
            # Only repeat probes and readbacks. Never replay a timed-out write.
            if op in ('api.status','paint3d.preview') and '"NotReady"' in message:
                time.sleep(.25)
                continue
            raise RuntimeError(f'{op} : {message[:800]}')
        return json.loads(result.stdout) if op != 'download' else None

    def execute(self, job, dest, final, log):
        self.deadline = time.monotonic() + float(job.get('timeout',180))
        while not self.descriptor.is_file():
            if self.process.poll() is not None or time.monotonic() >= self.deadline:
                raise RuntimeError('Démarrage du processus impossible')
            time.sleep(.1)
        call = self.invoke
        status = call('api.status')
        if not status.get('batchWorker'):
            raise RuntimeError('Le processus ne confirme pas son isolation. Mettez Shaderixel à jour.')
        if status['busy']:
            raise RuntimeError(f"Éditeur occupé ({status['phase']})")
        log('import')
        options = dict(mesh='file',path=job['source'],name=job['id'],resolution=job.get('resolution',1024),
                       preserveUvs=job.get('preserveUvs',True))
        if job.get('autoUv'):
            options.update(autoUv=True,preserveUvs=False)
        if 'channels' in job:
            options['channels']=job['channels']
        call('paint3d.new',**options)
        info = call('paint3d.info')
        run = dict(version=1,source=job['source'],seed=job['seed'],uv=info['uv'],steps=[],views=[],
                   mesh=info['mesh'],textureSets=info['textureSets'],udims=info['udims'],materials=info['materials'])
        layers = {}
        outputs = []

        def write(path, data):
            path.write_text(json.dumps(data,ensure_ascii=False,indent=2),encoding='utf-8')

        def relocate(data):
            if isinstance(data,dict):
                return {k:relocate(v) for k,v in data.items()}
            if isinstance(data,list):
                return [relocate(v) for v in data]
            if isinstance(data,str) and Path(data).is_absolute() and Path(data).is_relative_to(dest):
                return str(final/Path(data).relative_to(dest))
            return data

        def bake(spec):
            kind = spec.get('kind','smart_masks')
            call('paint3d.bake',action='start',**dict(spec,kind=kind))
            while True:
                result = call('paint3d.bake',action='status',kind=kind)
                log('bake',progress=result['progress'])
                if not result['running']:
                    break
                time.sleep(.4)
            if kind=='smart_masks' and not call('paint3d.info')['smartMaps']['available']:
                raise RuntimeError('Cartes du maillage indisponibles après cuisson')
            return result

        def view(params, label):
            name = 'preview.png' if label=='preview' else f'view-{len(run["views"]):03d}.png'
            result = call('paint3d.preview',**params)
            call('download',uri=result['reference']['uri'],file=dest/name)
            run['views'].append(dict(label=label,file=name,settings=result['settings']))
            outputs.append(name)

        def layer(spec):
            if 'procedural' in spec:
                material = call('paint3d.procedural',**spec['procedural'])['material']
            elif 'reference' in spec:
                material = call('paint3d.project_reference',**spec['reference'])['material']
            elif 'projection' in spec:
                material = call('paint3d.projection',**spec['projection'])['material']
            else:
                material = call('paint3d.material',action='fill',**spec['fill'])['id']
            if 'generator' in spec:
                generator = dict(spec['generator'])
                generator.setdefault('seed',job['seed'])
                if isinstance(generator.get('source'),str):
                    generator['source'] = layers[generator['source']]
                call('paint3d.generator',material=material,**generator)
            if 'key' in spec:
                if spec['key'] in layers:
                    raise ValueError(f"Clé de calque en double {spec['key']}")
                layers[spec['key']]=material
            return dict(material=material)

        def diagnose(op, args, folder):
            options=dict(args)
            apply=options.pop('apply',True) if op=='reproject' else False
            result = call('paint3d.'+op,folder=str(dest/folder),**options)
            log('diagnostics',operation=op,covered=result['covered'],missed=result['missed'],
                missRate=result['missRate'],overlaps=result['overlaps'],missing=result.get('missing',[]))
            write(dest/folder/'report.json',relocate(result))
            outputs.append(folder+'/report.json')
            rules = job.get('validate',{})
            for metric,limit in rules.items():
                if metric not in ('missRate','overlaps','degenerateTriangles','outsideTriangles','coverage'):
                    raise ValueError(f'Critère inconnu {metric}')
                if metric=='missRate' and op=='analyze':
                    continue
                value = result[metric]
                if (value<limit if metric=='coverage' else value>limit):
                    raise ValueError(f'{op} {metric}={value}, limite {limit}')
            if apply:
                if result['missRate']>=1:
                    raise ValueError('Aucune correspondance de reprojection')
                call('paint3d.import_maps',publishedFolder=str(final/folder),**result['maps'])
            return result

        steps = job.get('steps')
        if steps is None:
            steps = []
            def add(op,params):
                steps.append(dict(op=op,params=params))
            if 'analyze' in job or 'validate' in job:
                add('analyze',job.get('analyze',{}))
            for key in ('reproject','maps'):
                if key in job:
                    add(key,job[key])
            for mask in job.get('corrections',[]):
                add('mask',mask)
            if job.get('bake'):
                add('bake',job['bake'])
            for item in job.get('layers',[]):
                add('layer',item)
            for key in ('ice','pom','finish','environment'):
                if key in job:
                    add(key,job[key])
        elif set(job).intersection(('analyze','reproject','maps','corrections','layers','ice','pom','finish','environment','bake')):
            raise ValueError('Utilisez steps ou les étapes abrégées séparément')
        steps = list(steps)
        if self.through is not None:
            if not 0<=self.through<=len(steps):
                raise ValueError('Étape hors limites')
            steps=steps[:self.through]
        for i,step in enumerate(steps,1):
            if step.get('enabled',True) is False:
                continue
            op, args = step['op'],step.get('params',{})
            log(op,step=i)
            if op=='bake':
                result=bake(args)
            elif op=='layer':
                result=layer(args)
            elif op in ('reproject','analyze'):
                result=diagnose(op,args,f'{i:02d}-{op}')
            elif op=='maps':
                result=call('paint3d.import_maps',**args)
            elif op=='mask':
                result=call('paint3d.mask',action='add',**args)
            elif op=='smart_material':
                result=call('paint3d.smart_material',action='apply',name=args['name'])
            elif op in ('ice','pom','finish','environment','camera','procedural'):
                result=call('paint3d.'+op,**args)
            else:
                raise ValueError(f'Étape inconnue {op}')
            run['steps'].append(dict(index=i,op=op,result=relocate(result)))
        recipe = {k:v for k,v in job.items() if k not in ('analyze','reproject','maps','corrections','layers','ice','pom','finish','environment','bake')}
        recipe['steps']=steps
        if job.get('project'):
            log('save')
            name=job['id']+'.sx3d'
            call('document.save',path=str(dest/name))
            outputs.append(name)
        if 'preview' in job:
            log('preview')
            view(job['preview'],'preview')
        if 'review' in job:
            spec=job['review']
            defaults=dict(width=512,height=512,yaw=.65,pitch=.25,exposure=0,lightYaw=.8,lightPitch=.9,lightIntensity=1.6)
            defaults.update(spec.get('camera',{}))
            count=spec.get('turntable',0)
            variants=spec.get('variants',[dict(label='Raster'),dict(label='Ray tracing',renderer='pathtrace')])
            if not isinstance(count,int) or not 0<=count<=120 or len(variants)>32:
                raise ValueError('120 angles et 32 variantes maximum')
            first=len(run['views'])
            for index,variant in enumerate(variants,1):
                params={**defaults,**variant}
                if params.get('studio','scene')!='scene':
                    for key in ('lightYaw','lightPitch','lightIntensity'):
                        if key not in spec.get('camera',{}) and key not in variant:
                            params.pop(key,None)
                label=params.pop('label',f'Vue {index}')
                log('review',view=label)
                view(params,label)
            if spec.get('compare'):
                run['comparisons']=compare_views(dest,run['views'][first:])
            for frame in range(count):
                view(dict(defaults,yaw=defaults['yaw']+math.tau*frame/count),f'Rotation {frame+1}/{count}')
        if run['views'] and 'review' in job:
            contact_sheet(dest/'review.html',job['id'],run['views'],run.get('comparisons',[]))
        if 'unreal' in job:
            log('export')
            result = call('paint3d.export_unreal',folder=str(dest/'Unreal'),**job['unreal'])
            path = Path(result['manifest'])
            manifest=relocate(json.loads(path.read_text('utf-8')))
            if job.get('project'):
                manifest['source'] = str(final/(job['id']+'.sx3d'))
            write(path,manifest)
            run['unreal']=relocate(result)
            outputs.append(path.relative_to(dest).as_posix())
        for target,params in job.get('textures',{}).items():
            preset={'unity-hdrp':1,'unity-urp':2,'gltf':3}[target]
            log('textures',target=target)
            if set(params)-{'size','atlas','format','normal','padding'}:
                raise ValueError('Options de textures non reconnues')
            files=call('paint3d.export',folder=str(dest/target),name=job['id'],preset=preset,**params)['files']
            if not files:
                raise RuntimeError(f'Aucune texture exportée pour {target}')
            outputs.extend(Path(path).relative_to(dest).as_posix() for path in files)
        if 'gltf' in job:
            log('gltf')
            data=call('paint3d.export_gltf',folder=str(dest/'Model'),**job['gltf'])
            outputs.append('Model/Model.gltf')
            run['gltf']=relocate(data)
        if not outputs:
            raise ValueError('Choisissez au moins une sortie')
        run['files']={}
        for name in outputs:
            path=dest/name
            if not path.is_file() or not path.stat().st_size:
                raise RuntimeError(f'Sortie manquante {name}')
        for path in sorted(dest.rglob('*')):
            if path.is_file():
                run['files'][path.relative_to(dest).as_posix()]=digest(path)
        run['sourceHash']=digest(Path(job['source']))
        write(dest/'recipe.json',[recipe])
        write(dest/'report.json',run)


def digest(path):
    checksum=hashlib.sha256()
    with path.open('rb') as data:
        for chunk in iter(lambda:data.read(1024*1024),b''):
            checksum.update(chunk)
    return checksum.hexdigest()


def compare_views(folder, views):
    """Compare rendered PNG files in display RGB. Ignore alpha."""
    from PIL import Image, ImageChops, ImageStat

    if len(views)<2:
        raise ValueError('La comparaison attend au moins deux variantes')
    reference=views[0]
    with Image.open(folder/reference['file']) as image:
        a=image.convert('RGB')
    rows=[]
    for i,view in enumerate(views[1:],1):
        with Image.open(folder/view['file']) as image:
            if image.size!=a.size:
                raise ValueError('Les variantes comparées doivent avoir la même taille')
            diff=ImageChops.difference(a,image.convert('RGB'))
        stat=ImageStat.Stat(diff)
        name=f'diff-{i:03d}.png'
        diff.point(lambda x:min(255,4*x)).save(folder/name)
        mask=diff.getchannel(0)
        for channel in (1,2):
            mask=ImageChops.lighter(mask,diff.getchannel(channel))
        rows.append(dict(reference=reference['label'],variant=view['label'],file=name,
                         meanAbsoluteError=sum(stat.mean)/3,
                         rmse=math.sqrt(sum(x*x for x in stat.rms)/3),
                         changedFraction=1-mask.histogram()[0]/(a.width*a.height)))
    return rows


def contact_sheet(path,title,views,comparisons=()):
    cells=[]
    for item in views:
        label=html.escape(str(item['label']))
        caption=html.escape(json.dumps(item['settings'],ensure_ascii=False,indent=2))
        cells.append(f'<figure><a href="{item["file"]}"><img src="{item["file"]}" alt="{label}"></a>'
                     f'<figcaption>{label}</figcaption><details><summary>Réglages</summary><pre>{caption}</pre></details></figure>')
    for row in comparisons:
        label=html.escape(str(row["reference"])+" / "+str(row["variant"]))
        cells.append(f'<figure><a href="{row["file"]}"><img src="{row["file"]}" alt="{label}"></a>'
                     f'<figcaption>Écart ×4 · {label}</figcaption>'
                     f'Écart absolu moyen {row["meanAbsoluteError"]:.2f} / 255<br>'
                     f'RMSE {row["rmse"]:.2f} · Pixels modifiés {row["changedFraction"]:.1%}</figure>')
    title=html.escape(title)
    path.write_text(f'<!doctype html><html lang="fr"><meta charset="utf-8"><title>{title}</title>'
                    '<style>body{background:#12151a;color:#eee;font:16px system-ui;margin:3vw}main{display:grid;'
                    'grid-template-columns:repeat(auto-fit,minmax(min(100%,360px),1fr));gap:18px}figure{margin:0;'
                    'background:#20252c;padding:1rem}img{width:100%}figcaption{font-weight:bold;padding:.7rem 0}'
                    'summary{color:#8cd6cf;cursor:pointer}pre{white-space:pre-wrap;overflow-wrap:anywhere}</style>'
                    f'<h1>{title}</h1><main>{"".join(cells)}</main></html>',encoding='utf-8')


def run(app, jobs, out, retry, through=None):
    out.mkdir(parents=True,exist_ok=True)
    journal = out/'jobs.jsonl'
    previous = {}
    if retry:
        for line in journal.read_text('utf-8').splitlines():
            entry = json.loads(line)
            previous[entry['id']] = entry['state']
    elif journal.exists():
        raise ValueError('Journal existant. Utilisez --retry-failed ou un nouveau répertoire.')
    ids = [row['id'] for row in jobs]
    if len(set(i.lower() for i in ids)) != len(jobs) or any(not re.fullmatch('[a-zA-Z0-9_-]{1,100}',i) for i in ids):
        raise ValueError('Identifiants uniques requis (lettres, chiffres, tiret, soulignement)')
    worker = None
    failed = 0
    with journal.open('a' if retry else 'x',encoding='utf-8') as report, tempfile.TemporaryDirectory(prefix='shaderixel-jobs-') as tmp:
        try:
            for job in jobs:
                key = job['id']
                if retry and previous.get(key) != 'failed':
                    continue
                job.setdefault('seed',int.from_bytes(hashlib.sha256(key.encode()).digest()[:2],'little'))
                dest = out/key
                def log(state, **details):
                    event = dict(id=key,state=state,time=time.time(),**details)
                    print(json.dumps(event,ensure_ascii=False),file=report,flush=True)
                log('starting',job=job,destination=str(dest))
                print(key,flush=True)
                try:
                    path = Path(job['source'])
                    if not path.is_absolute() or not path.is_file():
                        raise ValueError(f'Source absente ou non absolue : {path}')
                    if dest.exists():
                        raise FileExistsError(dest)
                    if worker is None:
                        worker = Worker(app,Path(tempfile.mkdtemp(dir=tmp)))
                    # Do not publish a partially written job. On Windows rename
                    # fails if another writer created the destination meanwhile.
                    with tempfile.TemporaryDirectory(prefix='.stage-',dir=out) as stage:
                        work = Path(stage)/key
                        work.mkdir()
                        worker.through=through
                        worker.execute(job,work,dest,log)
                        work.rename(dest)
                except (Exception,KeyboardInterrupt) as error:
                    failed += 1
                    log('failed',error=repr(error),source=job.get('source'))
                    print(key,repr(error),flush=True)
                    if worker:
                        worker.close()
                        worker = None
                    if isinstance(error,KeyboardInterrupt):
                        raise
                else:
                    log('done',progress=1)
        finally:
            if worker:
                worker.close()
    return int(bool(failed))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('jobs',type=Path)
    parser.add_argument('output',type=Path)
    parser.add_argument('--retry-failed',action='store_true')
    parser.add_argument('--through',type=int,help='Rejouer les N premières étapes et produire les sorties')
    args = parser.parse_args()
    raise SystemExit(run(installation(),json.loads(args.jobs.read_text('utf-8-sig')),args.output.resolve(),args.retry_failed,args.through))
