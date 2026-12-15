"""Exercise source fidelity, corrections, persistence and bake access. Requires NumPy and Pillow."""
import argparse
import json
from pathlib import Path
import tempfile
import time

import numpy as np
from PIL import Image

from test_api_decals import marker
from test_graph_access import run_instance
from test_paint3d_delivery import minimize_fixture
from test_shaderixel_mcp import provider


def checked(client):
    def call(op, **args):
        reply = client.tool(op, **args)
        assert not reply.get('isError'), (op, str(reply)[:500])
        return reply['structuredContent']
    return call


def rgb(path):
    with Image.open(path) as image:
        return np.asarray(image.convert('RGB'))


def exercise(build, backend, root, mock, study, radoub):
    start = root / 'start.png'
    marker(start)
    size = 4096 if study else 1024
    project = root / 'source.sx3d'
    if study:
        files = {k: study / 'PBR' / ('T_AL03_' + k + '.png') for k in ('BaseColor','NormalDX','ORM','Masques','Height')}
        model = dict(mesh='file', path=str(study / 'AL03_Nacre.glb'), preserveUvs=True)
        args = dict(embedded=True, slot='Surface')
    else:
        files = {}
        y, x = np.indices((size, size), dtype=np.uint8)
        for key, data in [('BaseColor',(x,y,x)), ('NormalDX',(x,y,x|255)), ('ORM',(y,x,y)),
                          ('Masques',(x,y,x^y)), ('Height',(x,x,x))]:
            files[key] = root / (key + '.png')
            Image.fromarray(np.stack(data,axis=2)).save(files[key])
        args = dict(baseColor=str(files['BaseColor']), normal=str(files['NormalDX']),
                    normalConvention='DirectX', orm=str(files['ORM']))
        model = dict(mesh='cube')
    args.update(masks=str(files['Masques']), height=str(files['Height']))
    mask = rgb(files['Masques'])[:,:,0]
    source = rgb(files['ORM'])
    color, normal = rgb(files['BaseColor']), rgb(files['NormalDX'])
    expected = source.copy()
    expected[:,:,1] = np.clip(source[:,:,1] + .15*mask + .5, 0, 255).astype(np.uint8)

    def verify(call, label, corrected):
        result = call('paint3d.export_unreal', folder=str(root / label), materialOnly=True)
        manifest = json.loads(Path(result['manifest']).read_text('utf-8'))
        assert 'pom' not in manifest and result['normalConvention'] == 'DirectX'
        assert len(manifest['bakedCorrections']) == 3
        for role, reference in [('ORM', expected if corrected else source),
                                ('BaseColor', color), ('Normal', normal)]:
            out = rgb(next((root / label).glob('*_' + role + '.png')))
            diff = np.abs(out.astype(np.int16)-reference)
            print(label, role, 'max byte error', diff.max(), 'mean', round(diff.mean(),5))
            assert diff.max() <= 1, (role, np.unravel_index(diff.argmax(), diff.shape))
            if role == 'ORM':
                assert not np.any(diff[:,:,1][mask==0]), 'Unmasked pixels changed'

    def first(client, cli):
        call = checked(client)
        call('paint3d.new', **model, resolution=size, channels=['base_color','roughness','metallic','normal','occlusion'])
        bad = client.tool('paint3d.import_maps', normal=str(files['NormalDX']))
        assert bad.get('isError') and not call('paint3d.info')['sources']
        bad = client.tool('paint3d.import_maps', baseColor=str(files['BaseColor']), masks=str(root / 'missing.png'))
        assert bad.get('isError') and not call('paint3d.info')['sources']
        print('import',size)
        info = call('paint3d.import_maps', **args)
        assert info['sources']['normal']['input'] == ('OpenGL' if study else 'DirectX')
        ids = []
        for name, channel in zip(('Cuivre','Oxydation','Sel'),'rgb'):
            item = call('paint3d.mask', action='add', name=name, channel=channel)['masks'][-1]
            ids.append(item['id'])
        assert len(set(ids)) == 3
        view = call('paint3d.mask_preview', id=ids[0])
        cli.download(view['reference']['uri'], root/'mask.png')
        assert np.array_equal(mask,rgb(root/'mask.png')[:,:,0])
        call('paint3d.mask', action='update', id=ids[0], delta=.15)
        verify(call, 'enabled', True)
        call('paint3d.mask', action='update', id=ids[0], enabled=False)
        verify(call, 'disabled', False)
        call('paint3d.mask', action='update', id=ids[0], enabled=True)
        call('document.save', path=str(project))
        print('saved bytes', project.stat().st_size)
        return ids

    def second(client, cli):
        call = checked(client)
        info = call('paint3d.info')
        assert [m['id'] for m in info['masks']] == ids and info['masks'][0]['delta'] == .15
        assert not info['pom']['enabled'] and info['pom']['source'] == 'image'
        verify(call, 'reopened', True)
        call('paint3d.mask', action='move', id=ids[0], index=2)
        assert call('paint3d.mask', action='delete', id=ids[0])['masks'] == info['masks'][1:]
        verify_model = dict(mesh='file',path=str(radoub / 'FBX' / 'SM_HG_42.fbx')) if radoub else dict(mesh='cube')
        call('paint3d.new', **verify_model, resolution=1024)
        import sys
        if sys.platform == 'win32':
            minimize_fixture(cli.pid)
        item = call('paint3d.material', action='fill', roughness=.8)
        params = dict(material=item['id'],type='edge',amount=.6,seed=47,scale=12)
        assert client.tool('paint3d.generator',**params).get('isError')
        call('paint3d.bake', action='start',kind='smart_masks',size=1024)
        deadline = time.monotonic()+80
        phases = set()
        while True:
            status = call('api.status')
            phases.add(status['phase'])
            assert status['ready'] and time.monotonic() < deadline, status
            if not call('paint3d.bake',action='status',kind='smart_masks')['running']:
                break
            time.sleep(.15)
        assert call('paint3d.info')['smartMaps']['available']
        call('paint3d.generator',**params)
        for idx, arg in enumerate([dict(smartMap='convexity'),dict(material=item['id'])]):
            pic = call('paint3d.mask_preview',**arg)
            cli.download(pic['reference']['uri'],root/f'edge-{idx}.png')
            assert np.ptp(rgb(root/f'edge-{idx}.png')) > 0
        print('PASS smart bake, preview and status',phases)
    ids = run_instance(build,root,start,mock,backend,'free',256,first)
    if not study:
        for path in files.values():
            path.unlink()
    reopened = root/'reopen'
    reopened.mkdir()
    run_instance(build,reopened,project,mock,backend,'free',size,second)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('build',type=Path)
    parser.add_argument('--backend',default='d3d12',choices=['d3d12','vulkan'])
    parser.add_argument('--al03',type=Path)
    parser.add_argument('--radoub',type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='maps-',dir=args.build.resolve()) as temp, provider() as mock:
        exercise(args.build.resolve(),args.backend,Path(temp),mock,args.al03,args.radoub)
