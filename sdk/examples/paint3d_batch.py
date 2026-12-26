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
import struct
import tempfile
import time


def corrected_companion(src,dst):
    """Write a separate CV2 companion. Change only components outside [0,1] by <= 1e-6."""
    buf=bytearray(src.read_bytes())
    magic,n,triangles,flags=struct.unpack_from('<4I',buf)
    if magic!=0x135295e or flags or not n or not triangles or len(buf)<16+40*n+12*triangles:
        raise ValueError('Compagnon CV2 invalide')
    result={'inputSHA256':hashlib.sha256(buf).hexdigest(),'tolerance':1e-6,'modified':0,'examples':[]}
    for i in range(n*4):
        offset=16+24*n+i*4
        value=struct.unpack_from('<f',buf,offset)[0]
        if 0<=value<=1:
            continue
        if not math.isfinite(value) or value< -1e-6 or value>1+1e-6:
            raise ValueError(f"{src} / sommet {i//4} / {'RGBA'[i%4]} / {value!r}")
        result['modified']+=1
        if len(result['examples'])<32:
            result['examples'].append(dict(vertex=i//4,channel='RGBA'[i%4],original=value))
        struct.pack_into('<f',buf,offset,max(0.,min(1.,value)))
    if result['modified']:
        dst.parent.mkdir(parents=True,exist_ok=True)
        with dst.open('xb') as handle:
            handle.write(buf)
        result['outputSHA256']=hashlib.sha256(buf).hexdigest()
    return result


def expand_intent(job):
    """Turn a high-level request into a replayable batch without changing the caller's object."""
    if 'mesh' not in job:
        return dict(job)
    item=dict(job)
    mesh=Path(item.pop('mesh'))
    item.setdefault('source',str(mesh))
    item.setdefault('id',re.sub(r'[^a-zA-Z0-9_-]','_',mesh.stem))
    item.setdefault('preserveUvs',False)
    item.setdefault('analyze',{})
    item.setdefault('project',True)
    options={k:item.pop(k) for k in ('style','materials','age','environment','wear','unitToCm','frequency','growth','moisture') if k in item}
    if 'generate' in item:
        options.update(item.pop('generate'))
    item['generate']=options
    item.setdefault('bake',dict(kind='smart_masks',size=min(2048,item.get('resolution',1024))))
    item.setdefault('review',dict(camera=dict(width=512,height=512),variants=[
        dict(label='Studio',studio='softbox'),dict(label='Rasante',studio='grazing'),
        dict(label='Path tracing',studio='softbox',renderer='pathtrace',samples=32,bounces=4)]))
    item.setdefault('unreal',dict(materialOnly=True,detail=True,shareTextures=True))
    return item


def photo_reference(value):
    """Arguments of paint3d.project_reference for the `reference` of a layer: one call as it is, an aligned-photo file
    alone, or several aligned photos with their weights."""
    if isinstance(value,str):
        return dict(views=value)
    if isinstance(value,dict):
        if 'weight' not in value:
            return value
        value=[value]
    if not isinstance(value,list) or not value or not all(isinstance(item,dict) for item in value):
        raise ValueError('reference attend un fichier de photos calées, un objet ou une liste d’objets')
    result,photos={},[]
    for item in value:
        item=dict(item)
        if not item.get('views') or not item.get('view'):
            raise ValueError('Plusieurs reference demandent des photos calées : indiquez views et view pour chacune')
        photo={key:item.pop(key) for key in ('view','weight','mask','keep','minFacing') if key in item}
        for key,setting in item.items():
            if key not in ('views','name','unitToCm','meshUp'):
                raise ValueError(f'reference : {key} ne s’applique pas à plusieurs photos')
            if result.setdefault(key,setting)!=setting:
                raise ValueError(f'reference : {key} doit être le même pour toutes les photos')
        photos.append(photo)
    return dict(result,photos=photos)


def aligned_images(path):
    """Photos named by a file of aligned photos, none for any other file."""
    if path.suffix.lower()!='.json':
        return []
    try:
        data=json.loads(path.read_text('utf-8-sig'))
        if data.get('schema')!='meshshade.photo_views.v1':
            return []
        return [str(path.parent/view['image']) for view in data['views']]
    except (OSError,ValueError,KeyError,TypeError,AttributeError):
        return []


def fingerprint(job, through=None):
    """Identify a job by its recipe and by the content of every file it names."""
    files={}
    def visit(value):
        if isinstance(value,dict):
            for v in value.values():
                visit(v)
        elif isinstance(value,list):
            for v in value:
                visit(v)
        elif isinstance(value,str) and 3<len(value)<1024 and value not in files:
            path=Path(value)
            try:
                if path.is_absolute() and path.is_file():
                    files[value]=digest(path)
                    visit(aligned_images(path))
            except OSError:
                pass
    visit(job)
    recipe=json.dumps(dict(job=job,through=through),sort_keys=True,ensure_ascii=False)
    return dict(recipe=hashlib.sha256(recipe.encode()).hexdigest(),inputs=files)


def published(dest, current):
    """Accept an existing output only if it is complete, unchanged and made from the same recipe and files."""
    try:
        report=json.loads((dest/'report.json').read_text('utf-8'))
        files,known=report['files'],report.get('fingerprint')
    except (OSError,ValueError,KeyError,TypeError):
        raise FileExistsError(f'{dest} : dossier existant sans rapport de lot complet. Choisissez un autre dossier de sortie ou déplacez celui-ci.') from None
    if not known:
        raise FileExistsError(f'{dest} : sortie créée par une version qui n’enregistrait pas la recette. Elle ne peut pas être vérifiée.')
    altered=[name for name,value in files.items() if not (dest/name).is_file() or digest(dest/name)!=value]
    if altered:
        raise FileExistsError(f'{dest} : sortie incomplète ou modifiée ({", ".join(altered[:5])}).')
    if known!=current:
        changed=[name for name in current['inputs'] if known['inputs'].get(name)!=current['inputs'][name]]
        raise FileExistsError(f'{dest} : sortie faite avec '+('une autre recette' if known['recipe']!=current['recipe'] else
                              'd’autres fichiers ('+', '.join(changed[:5])+')')+'. Choisissez un autre dossier de sortie.')


def placement_plan(ids, seed):
    if not isinstance(ids,list) or not ids or not all(isinstance(s,str) and re.fullmatch('[a-zA-Z0-9_-]{1,80}',s) for s in ids):
        raise ValueError('Liste de placements non vide avec identifiants simples requise')
    if len(set(s.lower() for s in ids))!=len(ids):
        raise ValueError('Identifiants de placements dupliqués')
    result=[]
    for ident in ids:
        h=hashlib.sha256(f'{seed}/{ident}'.encode()).digest()
        result.append(dict(id=ident,VariationSeed=int.from_bytes(h[:2],'little'),Variation=round(.18+.55*h[2]/255,5)))
    return result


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
    gate = None  # gpu_state.Gate: wait between steps while another program needs the card

    def __init__(self, app, profile, *, vulkan=False):
        self.cli = app/'ShaderixelCli.exe'
        self.state = profile/'state'
        self.env = dict(os.environ, SHADERIXEL_BATCH_PROFILE=str(profile),
                        SHADERIXEL_LINK_DISABLE='1', SHADERIXEL_MCP_STATE_DIR=str(self.state))
        (profile/'batch-worker.json').write_text('{}', encoding='utf-8')
        (profile/'config').mkdir()
        settings = {'updates': {'checkAtStartup': False}, 'ai': {'mcpProfile':'free'}}
        (profile/'config'/'shaderixel_settings.json').write_text(json.dumps(settings),encoding='utf-8')
        executable = 'ShaderixelVk.exe' if vulkan else 'Shaderixel.exe'
        self.process = subprocess.Popen([str(app/executable),'--mcp'],cwd=profile,env=self.env)
        self.descriptor = self.state/f'instance-{self.process.pid}.json'

    def close(self):
        if self.process.poll() is None:
            self.process.terminate()
        self.process.wait(timeout=20)

    def invoke(self, op, /, **args):  # (an operation may have a parameter called op)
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
            if op in ('api.status','paint3d.preview','paint3d.preview_parts') and '"NotReady"' in message:
                time.sleep(.25)
                continue
            raise RuntimeError(f'{op} : {message[:800]}')
        return json.loads(result.stdout) if op != 'download' else None

    def execute(self, job, dest, final, log, job_id=None):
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
        preflights=[]
        candidates=job.get('steps',[])
        if self.through is not None:
            candidates=candidates[:self.through]
        requests=[s.get('params',{}) for s in candidates if s.get('op')=='ice' and s.get('enabled',True)]
        if 'ice' in job and self.through is None:
            requests.append(job['ice'])
        for entry in requests:
            if entry.get('maskSource')!='cvmesh':
                continue
            args={k:entry[k] for k in ('companion','repairRoundoff','assetId','Scale','spanCm') if k in entry}
            report=call('paint3d.ice_validate',**args)
            log('ice-preflight',report=report)
            if not report['valid']:
                raise ValueError(report['code']+' — '+report['message'])
            if job.get('saveCorrectedCompanion') and report['repaired']:
                filename='Corrected/'+str(len(preflights))+'.cvmesh'
                report['copy']=corrected_companion(Path(args['companion']),dest/filename)
                report['copy']['path']=filename
            preflights.append(report)
        atlas=None
        embedded=[s.get('params',{}) for s in candidates if s.get('op')=='maps' and s.get('enabled',True) is not False]
        if 'maps' in job:
            embedded.append(job['maps'])
        if any(entry.get('embedded') for entry in embedded) or job.get('atlas'):
            # Known before any texture is allocated.
            check=call('paint3d.check_source',path=job['source'])
            log('source-preflight',report=check)
            if job.get('atlas'):
                if 'steps' in job or 'reproject' in job or not isinstance(job.get('maps'),dict) or not job['maps'].get('embedded'):
                    raise ValueError('atlas accompagne maps.embedded, sans steps ni reproject')
                if not check['paths']['reproject']:
                    raise ValueError('Source non reprojetable : '+' '.join(check['issues']))
                atlas=check
            elif not check['paths']['import_maps']:
                raise ValueError('Import direct impossible : '+' '.join(check['issues'])+
                    (' Ajoutez "atlas": true pour déplier le modèle et y transférer ses matériaux. Le modèle livré aura de nouveaux UV.'
                     if check['paths']['reproject'] else ''))
        log('import')
        options = dict(mesh='file',path=job['source'],name=job['id'],resolution=job.get('resolution',1024),
                       preserveUvs=job.get('preserveUvs',True))
        if job.get('autoUv') or atlas:
            options.update(autoUv=True,preserveUvs=False)
        if job.get('canonicalCharacter'):
            if job.get('preserveUvs') or job.get('autoUv'):
                raise ValueError('canonicalCharacter requires four equal UV tiles')
            options.update(canonicalCharacter=True,preserveUvs=False)
        if 'channels' in job:
            options['channels']=job['channels']
        call('paint3d.new',**options)
        info = call('paint3d.info')
        run = dict(version=1,source=job['source'],seed=job['seed'],uv=info['uv'],steps=[],views=[],
                   mesh=info['mesh'],textureSets=info['textureSets'],udims=info['udims'],materials=info['materials'])
        if preflights:
            run["iceValidation"]=preflights
        if atlas:
            run['sourceCheck']=atlas
            run.setdefault('warnings',[]).append('Matériaux réunis dans un atlas : livrez le modèle exporté avec ses nouveaux UV.')
        layers = {}
        outputs = []

        def pause():
            if self.gate:  # its own memory is already taken: only the load of the others counts
                self.deadline+=self.gate.wait(lambda reason:log('gpu-wait',reason=reason),{self.process.pid},memory=False)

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
            return wait_bake(kind)

        def wait_bake(kind):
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
                material = call('paint3d.project_reference',**photo_reference(spec['reference']))['material']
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
            apply=options.pop('apply','selectionMask' not in options) if op=='reproject' else False
            result = call('paint3d.'+op,folder=str(dest/folder),**options)
            log('diagnostics',operation=op,covered=result['covered'],missed=result['missed'],
                missRate=result['missRate'],overlaps=result['overlaps'],missing=result.get('missing',[]))
            if result['degenerateTriangles']:
                run.setdefault('warnings',[]).append(
                    f"{op} — {result['degenerateTriangles']} triangles de surface UV nulle. "
                    "Contrôlez le dépliage et la géométrie des petites faces avant livraison.")
            if result.get('reducedDetail',0)>.5:
                run.setdefault('warnings',[]).append(
                    f"{op} — l’atlas est au moins deux fois moins fin que les textures d’origine sur {result['reducedDetail']:.0%} de la surface. "
                    "Augmentez la résolution, ou gardez les textures répétées dans le moteur.")
            if result['overlaps']:
                run.setdefault('warnings',[]).append(
                    f"{op} — {result['overlaps']} pixels UV se chevauchent. "
                    "Pour des détails indépendants, utilisez autoUv et exportez le mesh avec ses nouveaux UV.")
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
            if atlas:
                # The same surface: short rays, and a front limit so close parallel faces keep their own material.
                add('reproject',{**dict(front=.002,back=.002,minDot=.25,padding=8),
                                 **(job['atlas'] if isinstance(job['atlas'],dict) else {}),**job['maps'],'sourceMesh':job['source']})
            for key in ('reproject','maps'):
                if key in job and not (atlas and key=='maps'):
                    add(key,job[key])
            for mask in job.get('corrections',[]):
                add('mask',mask)
            if job.get('bake'):
                add('bake',job['bake'])
            if 'generate' in job:
                add('generate',dict({'seed':job['seed']},**job['generate']))
            for item in job.get('layers',[]):
                add('layer',item)
            for key in ('ice','pom','finish','environment'):
                if key in job:
                    add(key,job[key])
        elif set(job).intersection(('analyze','reproject','maps','corrections','layers','ice','pom','finish','environment','bake','generate')):
            raise ValueError('Utilisez steps ou les étapes abrégées séparément')
        steps = list(steps)
        if self.through is not None:
            if not 0<=self.through<=len(steps):
                raise ValueError('Étape hors limites')
            steps=steps[:self.through]
        for i,step in enumerate(steps,1):
            if step.get('enabled',True) is False:
                continue
            pause()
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
            elif op=='generate':
                plan=call('paint3d.generate',**dict(args,dryRun=True))
                for metric in ('estimatedBCMiB','estimatedSurfaceMiB','texelsPerCm'):
                    if metric in job.get('budget',{}) and plan[metric]>job['budget'][metric]:
                        raise ValueError(f'{metric}={plan[metric]} dépasse le budget {job["budget"][metric]}')
                if not call('paint3d.info')['smartMaps']['available'] and not args.get('dryRun'):
                    bake(dict(kind='smart_masks',size=min(2048,options['resolution'])))
                result=call('paint3d.generate',**args)
            elif op=='smart_material':
                result=call('paint3d.smart_material',action='apply',**dict({'seed':job['seed']},**args))
                if result.get('baking'):
                    wait_bake('smart_masks')
            elif op in ('studio','semantics','vision','reference','review'):
                params=dict(args)
                if op=='studio':
                    params.setdefault('seed',job['seed'])
                    if params.get('profile')=='reference':
                        if not run.get('profile'):
                            raise ValueError('Étape reference requise avant ce profil')
                        params['profile']=run['profile']
                    if params.pop('useVision',False):
                        model=run.get('vision')
                        if not model or not model.get('assignments'):
                            raise ValueError('Classification visuelle vérifiée requise')
                        params.update({k:model[k] for k in ('fingerprint','planes','assignments')})
                if op=='vision' and params.get('action') not in ('check','classify'):
                    raise ValueError('Téléchargez le modèle explicitement dans Shaderixel avant le lot')
                result=call('paint3d.'+op,**params)
                if op=='vision':
                    while result.get('running'):
                        time.sleep(.4)
                        result=call('paint3d.vision',action='poll')
                    if params['action']=='classify':
                        run['vision']=result
                if op=='reference':
                    run['profile']=result['profile']
                if result.get('baking'):
                    wait_bake('smart_masks')
                name=f'{i:02d}-{op}.json'
                write(dest/name,relocate(result))
                outputs.append(name)
            elif op=='semantic_views':
                folder=f'{i:02d}-semantic_views'
                result=call('paint3d.semantic_views',folder=str(dest/folder),**args)
                outputs.append(folder+'/regions.json')
                outputs.extend(f'{folder}/{kind}-{v}.png' for kind in ('ids','view') for v in range(4))
            elif op=='growth':
                folder=f'{i:02d}-growth'
                params=dict({'seed':job['seed']},**args)
                params['folder']=str(dest/folder)
                result=call('paint3d.growth',**params)
                if result.get('mesh'):
                    outputs.extend([folder+'/Growth.obj',folder+'/Growth.mtl'])
            elif op=='features':
                result=call('paint3d.features',**args)
                name=f'{i:02d}-features.json'
                write(dest/name,result)
                outputs.append(name)
            elif op=='decal.scatter':
                result=call(op,**args)
            elif op=='fungi':
                folder=f'{i:02d}-fungi'
                params=dict({'seed':job['seed']},**args)
                params['folder']=str(dest/folder)
                result=call('paint3d.fungi',**params)
                if result.get('mesh'):
                    outputs.extend([folder+'/Fungi.obj',folder+'/Fungi.mtl'])
            elif op in ('ice','pom','finish','environment','camera','procedural'):
                result=call('paint3d.'+op,**args)
            else:
                raise ValueError(f'Étape inconnue {op}')
            run['steps'].append(dict(index=i,op=op,result=relocate(result)))
        recipe = {k:v for k,v in job.items() if k not in ('analyze','reproject','maps','corrections','layers','ice','pom','finish','environment','bake','generate')}
        recipe['steps']=steps
        if atlas:  # already turned into a reproject step
            recipe.pop('atlas')
            recipe.pop('preserveUvs',None)
            recipe['autoUv']=True
        if job.get('project'):
            log('save')
            name=job['id']+'.sx3d'
            call('document.save',path=str(dest/name))
            outputs.append(name)
            saved=call('paint3d.info')
            run['resources']=saved.get('resources',{})
            run['effectiveDiffusion']=saved.get('effectiveDiffusion',{})
        if 'preview' in job:
            log('preview')
            view(job['preview'],'preview')
        if 'parts' in job:
            # The material on the real models, in one image: see paint3d.preview_parts.
            log('parts')
            spec=job['parts'] if isinstance(job['parts'],dict) else dict(parts=job['parts'])
            spec=dict(spec,parts=[dict(path=item) if isinstance(item,str) else item for item in spec.get('parts',[])])
            result=call('paint3d.preview_parts',**spec)
            call('download',uri=result['reference']['uri'],file=dest/'parts.png')
            run['parts']=result['settings']
            outputs.append('parts.png')
            for item in result['settings']['parts']:
                for text in item.get('warnings',[]):
                    run.setdefault('warnings',[]).append(f"{item['label']} — {text}")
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
        if job.get('iceReview'):
            info=call('paint3d.info')
            if not (info.get('ice') or {}).get('enabled') or info['maskProfile']['maskSource']!='cvmesh':
                raise ValueError('iceReview requiert une glace active avec compagnon .cvmesh')
            args=dict(companion=info['sources']['masks']['source'],size=info['width'],Scale=info['ice']['Scale'],
                      repairRoundoff=info['maskProfile'].get('validation',{}).get('repairRoundoff',False))
            # Bounded pages keep tool responses small even for a damaged atlas.
            results=[]
            while True:
                validation=call('paint3d.ice_validate',**args,offset=len(results),limit=12)
                if not validation['valid']:
                    raise ValueError(validation['message'])
                page=validation['projection']
                results.extend(page['conflicts'])
                if not page.get('nextOffset') or len(results)>=96:
                    break
            page['conflicts']=results
            write(dest/'conflicts.json',page)
            outputs.append('conflicts.json')
            run['iceReview']=dict(file='conflicts.json',total=page['conflictingTexels'],listed=len(results))
            for channel,label in [(17,'Épaisseur'),(18,'Givre'),(2,'Rugosité'),(19,'Poids de diffusion')]:
                view(dict(viewChannel=channel,width=720,height=520),label)
            if results:
                entry=max(results,key=lambda e:abs(e['faces'][0]['thicknessCm']-e['faces'][1]['thicknessCm']))
                run['iceReview']['inspectedConflict']=entry['id']
                for face in entry['faces']:
                    view(dict(viewChannel=17,faces=[face['triangle']],width=480,height=360),
                         f"Face {face['triangle']} · {face['thicknessCm']:.2f} cm")
                    view(dict(viewChannel=20,faces=[face['triangle']],islands=True,width=480,height=360),
                         f"Îlot {face['island']}")
            if not any(row['op']=='analyze' and row['result']['size']==2048 for row in run['steps']):
                diagnose('analyze',{'size':2048},'uv-2k')
        if run['views'] and ('review' in job or job.get('iceReview')):
            contact_sheet(dest/'review.html',job['id'],run['views'],run.get('comparisons',[]))
        if 'unreal' in job:
            log('export')
            export=dict(job['unreal'])
            if 'placements' in job:
                export.update(detail=True,shareTextures=True)
                write(dest/'placements.json',placement_plan(job['placements'],job['seed']))
            result = call('paint3d.export_unreal',folder=str(dest/'Unreal'),**export)
            path = Path(result['manifest'])
            manifest=relocate(json.loads(path.read_text('utf-8')))
            if job.get('project'):
                manifest['source'] = str(final/(job['id']+'.sx3d'))
                manifest['sourceRelative'] = Path(os.path.relpath(final/(job['id']+'.sx3d'),final/path.parent.relative_to(dest))).as_posix()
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
        if 'placements' in job and 'unreal' not in job:
            raise ValueError('Les placements nécessitent un export Unreal')
        if 'unrealReference' in job:
            from surface_tools import compare
            if not run['views']:
                raise ValueError('Comparaison Unreal sans vue de référence Shaderixel')
            view_name=run['views'][0]['file']
            diff=compare(job['unrealReference'], dest/view_name, dest)
            diff['candidate']=view_name
            run['unrealComparison']=diff
            outputs.append('difference.png')
        if 'audit' in job:
            if 'unreal' not in job:
                raise ValueError('Le contrôle des cartes nécessite un export Unreal')
            from surface_tools import audit_material
            run['audit']=audit_material(dest/'Unreal',**job['audit'])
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
        run['fingerprint']=job_id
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


def run(app, jobs, out, retry, through=None, resume=False, gate=None):
    out.mkdir(parents=True,exist_ok=True)
    journal = out/'jobs.jsonl'
    previous = {}
    if retry:
        for line in journal.read_text('utf-8').splitlines():
            entry = json.loads(line)
            previous[entry['id']] = entry['state']
    elif resume and journal.exists():
        # A stopped run may leave an unfinished line.
        if not journal.read_bytes().endswith(b'\n'):
            with journal.open('a',encoding='utf-8') as report:
                report.write('\n')
    elif journal.exists():
        raise ValueError('Journal existant. Utilisez --resume, --retry-failed ou un nouveau répertoire.')
    if isinstance(jobs,dict):
        jobs=[jobs]
    jobs=[expand_intent(j) for j in jobs]
    ids = [row['id'] for row in jobs]
    if len(set(i.lower() for i in ids)) != len(jobs) or any(not re.fullmatch('[a-zA-Z0-9_-]{1,100}',i) for i in ids):
        raise ValueError('Identifiants uniques requis (lettres, chiffres, tiret, soulignement)')
    worker = None
    failed = 0
    with journal.open('a' if retry or resume else 'x',encoding='utf-8') as report, tempfile.TemporaryDirectory(prefix='shaderixel-jobs-') as tmp:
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
                    current=fingerprint(job,through)
                    if dest.exists():
                        published(dest,current)
                        log('reused',progress=1)
                        print(key,'reused',flush=True)
                        continue
                    if gate and (reason:=gate.look({worker.process.pid} if worker else (),worker is None)):
                        log('gpu-wait',reason=reason['reason'])
                        print(key,reason['reason'],flush=True)
                        if worker:  # a waiting editor would keep its video memory
                            worker.close()
                            worker = None
                        waited=gate.wait(lambda text:log('gpu-wait',reason=text))
                        log('gpu-free',waited=round(waited,1))
                    if worker is None:
                        worker = Worker(app,Path(tempfile.mkdtemp(dir=tmp)))
                    # Do not publish a partially written job. On Windows rename
                    # fails if another writer created the destination meanwhile.
                    with tempfile.TemporaryDirectory(prefix='.stage-',dir=out) as stage:
                        work = Path(stage)/key
                        work.mkdir()
                        worker.through=through
                        worker.gate=gate
                        worker.execute(job,work,dest,log,current)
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
    again=parser.add_mutually_exclusive_group()
    again.add_argument('--retry-failed',action='store_true')
    again.add_argument('--resume',action='store_true',help='Vérifier et réutiliser les sorties complètes, créer les autres')
    parser.add_argument('--through',type=int,help='Rejouer les N premières étapes et produire les sorties')
    parser.add_argument('--wait-gpu',action='store_true',help='Attendre que la carte graphique soit libre avant chaque tâche et chaque étape')
    parser.add_argument('--gpu-below',type=float,default=25,help='Occupation par les autres programmes sous laquelle la carte est libre, en %% (25)')
    parser.add_argument('--gpu-memory',type=int,default=4096,help='Mémoire vidéo libre demandée avant une tâche, en Mio (4096)')
    parser.add_argument('--gpu-timeout',type=float,help='Abandonner la tâche après cette attente, en minutes (sans limite)')
    args = parser.parse_args()
    gate = None
    if args.wait_gpu:
        from gpu_state import Gate
        gate = Gate(args.gpu_below,args.gpu_memory,patience=args.gpu_timeout and args.gpu_timeout*60)
    raise SystemExit(run(installation(),json.loads(args.jobs.read_text('utf-8-sig')),args.output.resolve(),args.retry_failed,args.through,args.resume,gate))
