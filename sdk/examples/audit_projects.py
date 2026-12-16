"""Audit Paint 3D projects from isolated copies using the installed CLI."""
import argparse
import json
from pathlib import Path
import shutil
import tempfile
import time

from paint3d_batch import Worker, installation


def inspect_project(app, path, check_paths=False):
    if path.suffix.lower()!='.sx3d' or not path.is_file():
        raise ValueError(f'Projet Paint 3D absent {path}')
    with tempfile.TemporaryDirectory(prefix='sx-reopen-') as tmp:
        base=Path(tmp)
        local=base/'moved'/path.name
        local.parent.mkdir()
        shutil.copyfile(path,local)
        worker=Worker(app,base)
        try:
            worker.deadline=time.monotonic()+240
            while not worker.descriptor.is_file():
                if worker.process.poll() is not None or time.monotonic()>=worker.deadline:
                    raise RuntimeError('Démarrage de Shaderixel impossible')
                time.sleep(.1)
            if not worker.invoke('api.status').get('batchWorker'):
                raise RuntimeError('Isolation du processus indisponible')
            worker.invoke('document.open',path=str(local))
            info=worker.invoke('paint3d.info')
            if 'resources' not in info and any(v.get('source') for v in info.get('sources',{}).values() if isinstance(v,dict)):
                raise RuntimeError('Cette version ne publie pas les dépendances des cartes')
            result=dict(project=str(path),mesh=info['mesh'],triangles=info['triangles'],
                        width=info['width'],height=info['height'],resources=info.get('resources',{}),
                        effectiveDiffusion=info.get('effectiveDiffusion'),missing=[],rebuildUnavailable=[])
            for role,state in result['resources'].items():
                meta=info['sources'][role]
                for key in ('width','height','colorSpace'):
                    if key in meta:
                        state[key]=meta[key]
                if not state['stored']:
                    result['missing'].append(role)
                if state['origin']=='file' and check_paths:
                    source=Path(meta['source'])
                    # No network probes from paths found in project metadata.
                    if source.is_absolute() and not source.drive.startswith('\\\\'):
                        state['sourceAvailable']=source.is_file()
                        if not state['sourceAvailable'] and state['stored']:
                            result['rebuildUnavailable'].append(role)
            result['ok']=not result['missing']
            return result
        finally:
            worker.close()


def audit(app, paths, output, check_paths=False):
    failures=0
    with output.open('x',encoding='utf-8') as fp:
        for i,path in enumerate(paths,1):
            try:
                result=inspect_project(app,path,check_paths)
            except Exception as exc:
                result=dict(project=str(path),ok=False,error=str(exc))
            failures+=int(not result['ok'])
            print(json.dumps(result,ensure_ascii=False),file=fp,flush=True)
            print(i,path.name,'OK' if result['ok'] else 'FAIL',flush=True)
    return int(bool(failures))


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output',type=Path)
    parser.add_argument('projects',type=Path,nargs='+')
    parser.add_argument('--check-paths',action='store_true',help='Vérifier aussi les chemins locaux indiqués dans les projets')
    args=parser.parse_args()
    raise SystemExit(audit(installation(),args.projects,args.output,args.check_paths))
