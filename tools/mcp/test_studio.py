"""Exercise procedural + smart material APIs through an isolated Shaderixel session."""
import argparse
import time
from pathlib import Path
import tempfile
import numpy as np
from test_api_decals import marker
from test_graph_access import run_instance
from test_material_inputs import checked, rgb
from test_shaderixel_mcp import provider


def exercise(build, backend, root, mock):
    start = root / 'start.png'
    marker(start)

    state = {}

    def verify(client, cli):
        call = checked(client)
        call('paint3d.new', mesh='sphere', resolution=1024)
        camera = call('paint3d.info')['camera']

        def preview(name, **args):
            data = call('paint3d.preview', width=256, height=256, **args)
            dst = root / (name + '.png')
            cli.download(data['reference']['uri'], dst)
            img = rgb(dst)
            assert np.ptp(img) > 10, (name, data)
            return img.astype(float)

        nodes = [
            dict(id='plate', effect='sx_industrial', params=dict(columns=8, pattern=0)),
            dict(id='grain', effect='sx_ridged', params=dict(seed=121)),
            dict(id='islands', effect='sx_flood', inputs=['plate']),
            dict(id='sdf', effect='sx_distance', inputs=['plate']),
            dict(id='warp', effect='sx_warp', inputs=['sdf', 'grain']),
            dict(id='worn', effect='sx_slope_blur', inputs=['warp', 'islands']),
            dict(id='finish', inputs=['worn'], code='//@name Gain\nfloat4 Effect(EffectContext c) { return Input(0,c.px); }'),
        ]
        layer = call('paint3d.procedural', nodes=nodes)['material']
        assert call('paint3d.procedural', material=layer)['graph']['height'] == 'finish'
        assert client.tool('paint3d.procedural', material=layer, nodes=nodes[::-1]).get('isError')
        assert client.tool('paint3d.procedural', material=layer, pbr={'metallic': 2}).get('isError')
        a = preview('procedural')
        call('paint3d.procedural', material=layer, height='islands')
        b = preview('islands')
        assert np.mean(abs(b-a)) > 1
        call('paint3d.procedural', material=layer, height='finish')
        assert np.allclose(preview('repeat'), a, atol=1)
        print('PASS procedural, editable layers, DAG validation, HLSL')
        call('paint3d.pom', enabled=True, scale=.035, minSteps=12, maxSteps=48)
        call('paint3d.finish', preset='standard', selfShadow=1, depthOffset=True)
        a = preview('flat', studio='grazing', parallax=False)
        b = preview('relief', studio='grazing')
        assert np.mean(abs(b-a)) > .1
        assert np.mean(abs(preview('softbox', studio='softbox', supersample=3)-b)) > 1
        assert client.tool('paint3d.preview',renderer='pathtrace',supersample=2).get('isError')
        assert call('paint3d.info')['camera'] == camera
        call('paint3d.pom', enabled=False)
        call('paint3d.procedural', material=layer, pbr={'metallic':0,'roughness':.05,'intensity':0})
        for renderer in ['raster','pathtrace']:
            opts=dict(studio='rim', renderer=renderer, samples=8, bounces=6, denoise=0)
            call('paint3d.finish', preset='standard')
            matte=preview('matte-'+renderer, **opts)
            call('paint3d.finish', preset='nacre')
            nacre=preview('nacre-'+renderer, **opts)
            call('paint3d.finish', preset='glass', thicknessCm=20, unitToCm=10)
            clear=preview('clear-'+renderer, **opts)
            call('paint3d.finish', preset='amber', thicknessCm=20, unitToCm=10)
            amber=preview('amber-'+renderer, **opts)
            diffs=[np.mean(abs(matte-nacre)), np.mean(abs(clear-amber))]
            print(renderer, 'coat and absorption MAE', diffs)
            assert min(diffs)>.15
        call('paint3d.finish', preset='standard')
        assert client.tool('paint3d.finish', absorption=[1, 0, 3]).get('isError')
        print('PASS POM, studio, refraction and volumetric attenuation')
        call('document.save', path=str(root/'studio.sx3d'))
        state['layer']=layer
        info = call('paint3d.smart_material', action='list')
        assert any(m['name']=='Acier de radoub' for m in info['library'])
        m = call('paint3d.material', action='fill', roughness=.5)['id']
        assert client.tool('paint3d.generator', material=m, type='vertex', index=5).get('isError')
        for kind in ['deposit', 'rain']:
            call('paint3d.generator', material=m, type=kind, amount=.72)
            mask=call('paint3d.mask_preview', material=m)
            cli.download(mask['reference']['uri'], root/(kind+'.png'))
            assert np.ptp(rgb(root/(kind+'.png'))) > 20, kind
        call('paint3d.smart_material', action='save', name='Test_A')
        assert client.tool('paint3d.smart_material', action='save', name='Test_A').get('isError')
        saved=call('paint3d.smart_material', action='list')['library']
        stack=next(m for m in saved if m['name']=='Test_A')
        assert any(l.get('procedural',{}).get('height')=='finish' for l in stack['layers'])
        call('paint3d.smart_material', action='apply', name='Test_A')
        call('paint3d.bake', action='start', kind='smart_masks', size=1024)
        for _ in range(600):
            if not call('paint3d.bake', action='status', kind='smart_masks')['running']:
                break
            time.sleep(.1)
        for kind in ['rust','corrosion','curvature']:
            call('paint3d.generator', material=m, type=kind, seed=7)
            mask=call('paint3d.mask_preview', material=m)
            cli.download(mask['reference']['uri'], root/(kind+'.png'))
            assert np.ptp(rgb(root/(kind+'.png'))) > 1, kind
        call('paint3d.smart_material', action='apply', name='Acier de radoub')
        preview('radoub', studio='softbox')
        print('PASS curvature, rust and corrosion')
        print('PASS exposure, selection validation, library save/apply')
        assert call('paint3d.info')['camera'] == camera
    run_instance(build, root, start, mock, backend, 'free', 256, verify)

    def reopen(client, cli):
        call = checked(client)
        assert call('paint3d.procedural', material=state['layer'])['graph']['height']=='finish'
        call('paint3d.procedural', material=state['layer'], height='plate')
        print('PASS editable graph after reload')
    second = root / 'second'
    second.mkdir()
    run_instance(build, second, root/'studio.sx3d', mock, backend, 'free', 1024, reopen)



if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('build', type=Path)
    parser.add_argument('--backend', default='d3d12')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='studio-', dir=args.build.resolve()) as temp, provider() as mock:
        exercise(args.build.resolve(), args.backend, Path(temp), mock)
