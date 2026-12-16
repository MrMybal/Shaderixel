"""Surface analysis, editable masks, skin transport and placement through a private instance."""
import argparse
import json
from pathlib import Path
import tempfile
import time

import numpy as np
from test_api_decals import marker
from test_graph_access import run_instance
from test_material_inputs import checked, rgb
from test_shaderixel_mcp import provider


def exercise(build, backend, root, mock, industrial=None, organic=None):
    start = root / 'marker.png'
    marker(start)

    def verify(client, cli):
        call = checked(client)

        def download(data, name):
            dst = root / (name + '.png')
            cli.download(data['reference']['uri'], dst)
            img = rgb(dst)
            assert np.ptp(img) > 10, name
            return img.astype(float)

        def preview(name, renderer='raster'):
            size = 512 if renderer == 'raster' else 256
            data = call('paint3d.preview', width=size, height=size, studio='softbox', renderer=renderer,
                        samples=8, supersample=2 if renderer == 'raster' else 1)
            return download(data, name)

        def create(name, mesh='sphere', **extra):
            call('paint3d.new', mesh=mesh, resolution=1024, **extra)
            info = call('paint3d.features', limit=2)
            print(name, 'patches', info['patches'], 'joints', info['joint']['count'],
                  'welds', info['weld']['count'], 'assembly', info['assembly']['count'],
                  'directional', info['directionalVertices'])
            assert len(info['joint']['segments']) <= 2
            if mesh == 'sphere':
                assert not info['assembly']['count'] and not info['joint']['count']
            plan = call('paint3d.generate', materials=[name], dryRun=True, seed=59)
            assert plan['style'] == 'morphology' and plan['wear'] == 0
            assert plan['recipe']['layers'][1]['mask']['seed'] == 59
            if name == 'layered_skin':
                assert 'epidermisCm' in plan['finish']
            if name in ['dermal_scales', 'living_rock']:
                result = call('paint3d.generate', materials=[name], seed=59)
            else:
                result = call('paint3d.smart_material', action='apply', name=name, seed=59)
            if result['baking']:
                for _ in range(600):
                    if not call('paint3d.bake', action='status', kind='smart_masks')['running']:
                        break
                    time.sleep(.1)
                assert call('paint3d.info')['smartMaps']['available']
            expected = call('paint3d.smart_material', action='describe', name=name)
            assert len(result['materials']) == result['layers'] == len(expected['layers'])
            return info, result['materials']

        info, ids = create('adaptive_panels', 'cube')
        assert info['patches'] == 6 and info['joint']['count'] == 12 and not info['weld']['count']
        preview('panels')
        for layer, name in zip(ids[1:3], ('panels-mask', 'hardware')):
            download(call('paint3d.mask_preview', material=layer), name)
        args = dict(path=str(start), mode='mesh', count=3, width=.21, height=.15)
        plan = call('decal.scatter', dryRun=True, **args)
        assert plan['count'] == 3 and not call('decal.list')['items'], plan
        assert len({item['patch'] for item in plan['items']}) == 3
        assert not call('decal.scatter', dryRun=True, path=str(start), width=4, height=4)['count']
        placed = call('decal.scatter', **args)['items']
        assert [x['center'] for x in placed] == [x['center'] for x in plan['items']]
        projected = call('decal.scatter', path=str(start), count=1, facing='+Y', mode='projected')['items'][0]
        assert projected['normal'][1] > .99 and projected['mode'] == 'projected'
        assert len(call('decal.list')['items']) == 4
        preview('decals')
        call('document.save', path=str(root/'panels.sx3d'))
        for preset in ['layered_skin', 'dermal_scales', 'fibrous_tissue', 'living_rock']:
            _, ids = create(preset)
            preview(preset)
            for i, layer in enumerate(ids[1:]):
                download(call('paint3d.mask_preview', material=layer), preset+'-'+str(i))
            if preset == 'layered_skin':
                for renderer in ['raster', 'pathtrace']:
                    call('paint3d.finish', preset='layered_skin', unitToCm=.15, melanin=0, blood=.05)
                    pale = preview('pale-'+renderer, renderer)
                    call('paint3d.finish', melanin=.8, blood=.8)
                    dark = preview('dark-'+renderer, renderer)
                    delta = np.mean(abs(pale-dark))
                    print(renderer, 'skin delta', delta)
                    assert delta > .8
                    call('paint3d.finish', dermisCm=.02, epidermisCm=.04)
                    shallow = preview('shallow-'+renderer, renderer)
                    assert np.mean(abs(dark-shallow)) > .1
                manifest = call('paint3d.export_unreal', folder=str(root/'Skin'), materialOnly=True, detail=True)
                payload = json.loads(Path(manifest['manifest']).read_text(encoding='utf-8'))
                assert payload['material']['skinProfile']['preset'] == 'layered_skin'
                assert any('Layered skin' in warning for warning in payload['warnings'])
            if preset == 'living_rock':
                wet = preview('wet')
                for i, kind in enumerate(['moss', 'lichen', 'fungi']):
                    call('paint3d.generator', material=ids[i+1], type=kind, growth=0)
                assert np.mean(abs(preview('bare')-wet)) > 1
        args = dict(seed=7, count=36, size=.16, growth=.9, moisture=.9)
        assert not call('paint3d.fungi', dryRun=True, growth=0)['count']
        result = call('paint3d.fungi', dryRun=True, **args)
        output = root/'colony'
        assert not output.exists()
        committed = call('paint3d.fungi', folder=str(output), **args)
        assert committed['count'] == result['count'] > 0
        assert Path(committed['mesh']).read_text().count('usemtl Cap') == result['count']
        assert client.tool('paint3d.fungi', folder=str(output), **args).get('isError')
        call('paint3d.new', mesh='file', path=committed['mesh'], resolution=1024, preserveUvs=True)
        preview('fungi-obj')
        for path, name in [(industrial, 'adaptive_panels'), (organic, 'dermal_scales')]:
            if path:
                create(name, 'file', path=str(path.resolve()), preserveUvs=True)
                preview('mesh-'+name)
        print('PASS morphology, placement, organic masks, layered skin and geometry')

    run_instance(build, root, start, mock, backend, 'free', 256, verify)
    reopened = root / 'reopened'
    reopened.mkdir()

    def check_reopen(client, cli):
        call = checked(client)
        assert len(call('decal.list')['items']) == 4
        data = call('paint3d.preview', width=512, height=512, studio='softbox', supersample=2)
        cli.download(data['reference']['uri'], reopened/'decals.png')
        assert np.mean(abs(rgb(reopened/'decals.png').astype(float) - rgb(root/'decals.png'))) < 1
        print('PASS project reopen')

    run_instance(build, reopened, root/'panels.sx3d', mock, backend, 'free', 1024, check_reopen)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('build', type=Path)
    parser.add_argument('--backend', default='d3d12', choices=['d3d12', 'vulkan'])
    for key in ['output', 'industrial', 'organic']:
        parser.add_argument('--'+key, type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='morphology-', dir=args.build.resolve()) as temp, provider() as mock:
        root = Path(temp)
        if args.output:
            root = args.output.resolve()
            root.mkdir(parents=True)
        exercise(args.build.resolve(), args.backend, root, mock, args.industrial, args.organic)
