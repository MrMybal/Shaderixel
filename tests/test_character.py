"""Offline end-to-end coverage. No editor, GPU, model service or downloads."""
import ast
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
from PIL import Image, ImageChops

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import mock_comfyui as mock

cli = Path(sys.argv[1]).resolve()
prefix = [cli, '--headless']
ops = {o['name']: o['inputSchema'] for o in json.loads(subprocess.check_output(prefix + ['list']))}
skin = 'shaderixel.character.generate_skin'
assert len(ops) == 4 and {2048, 4096, 8192} <= set(ops[skin]['properties']['resolution']['enum'])


def invoke(name, output, reject=False, **args):
    result = subprocess.run(prefix + ['invoke', name, '-'], capture_output=True, timeout=220,
                            input=json.dumps(dict(output=output, **args), default=str).encode())
    if reject:
        assert result.returncode and json.loads(result.stderr)['error']
        return
    assert not result.returncode, result.stderr
    reply = json.loads(result.stdout)
    assert Path(reply['manifest']) == output / 'textures.cychar'
    return json.loads(Path(reply['manifest']).read_text('utf8'))


def validate(folder, pack, size, style):
    assert pack['format'] == 'shaderixel.cychar.textures.v1'
    assert pack['resolution'] == size and pack['style'] == style
    zones = ['1001_Head', '1002_Body', '1003_Eyes', '1004_Mouth']
    assert [t['name'] for t in pack['tiles']] == zones
    base = {'Albedo', 'Normal', 'Cavity', 'ORM', 'Roughness', 'Height', 'SSS'}
    wrinkles = {'Regions0', 'Regions1', 'CompressionNormal', 'StretchNormal', 'CompressionCR', 'StretchCR', 'CyDNARegions1'}
    for tile in pack['tiles']:
        head = tile['name'] == zones[0]
        assert set(tile['maps']) == (base | wrinkles if head else base)
        assert tile['udim'] == int(tile['name'][:4])
        for key, meta in tile['maps'].items():
            assert meta['path'] == tile['name'] + '/' + key + '.png'
            path = folder / meta['path']
            with Image.open(path) as im:
                assert im.format == 'PNG' and im.size == (size, size)
                assert im.mode == {'RGB8':'RGB', 'RGBA8':'RGBA', 'R8':'L'}[meta['format']]
                if key == 'Albedo':
                    assert meta['colorSpace'] == 'sRGB' and im.info['srgb'] == 0
                else:
                    assert meta['colorSpace'] == 'linear' and im.info['gamma'] == 1
                im.verify()
            with Image.open(path) as im:
                if key.endswith('Normal'):
                    assert meta['convention'] == 'DirectX' and im.getextrema()[2][0] > 127
                if key == 'ORM':
                    assert im.getextrema()[2] == (0, 0)
                    for ch, role in enumerate(['Cavity', 'Roughness']):
                        with Image.open(path.with_name(role + '.png')) as ref:
                            assert not ImageChops.difference(im.getchannel(ch), ref).getbbox()
    bindings = pack['WrinkleRegionWeights']
    assert [b['parameter'] for b in bindings] == ['Wrinkle_' + k for k in (
        'Forehead', 'Glabella', 'CrowFeet_L', 'CrowFeet_R', 'Nasolabial_L', 'Nasolabial_R', 'Neck', 'Lips')]
    assert len({(b['map'], b['channel']) for b in bindings}) == 8
    dna = pack['GpuDnaWrinkleWeights']
    assert [b['region'] for b in dna[-2:]] == ['Lips', 'Neck']
    with Image.open(folder / zones[0] / 'Regions1.png') as kine, Image.open(folder / zones[0] / 'CyDNARegions1.png') as direct:
        assert direct.tobytes() == Image.merge('RGBA', [kine.getchannel(c) for c in 'RGAB']).tobytes()
    for b in bindings:
        with Image.open(folder / zones[0] / (b['map'] + '.png')) as masks:
            assert masks.mode == 'RGBA'
            channel = masks.getchannel(b['channel'].upper())
            assert channel.getextrema()[1] > 230
            if b['region'].endswith('_L'):
                assert channel.getbbox()[0] >= size // 2
            if b['region'].endswith('_R'):
                assert channel.getbbox()[2] <= size // 2
    for suffix in ['CR', 'Normal']:
        assert (folder / zones[0] / ('Compression' + suffix + '.png')).read_bytes() != (
            folder / zones[0] / ('Stretch' + suffix + '.png')).read_bytes()
    script = (folder / pack['unrealScript']).read_text('utf8')
    tree = ast.parse(script)
    compile(tree, 'Skin.py', 'exec')
    spec = next(ast.literal_eval(s.value) for s in tree.body if isinstance(s, ast.Assign)
                and isinstance(s.targets[0], ast.Name) and s.targets[0].id == 'spec')
    assert spec['regions'] == bindings and spec['mode'] == pack['materialProfile']
    assert spec['mode'] == ('skin_stylized' if style == 'stylized' else 'skin_sss_wrinkles')
    assert 'MSM_SUBSURFACE_PROFILE' in script and 'MP_OPACITY' in script and 'MP_NORMAL' in script
    assert 'Wrinkles' in script and 'TextureSampleParameter2D' in script


def photo_test(root):
    img = Image.new('RGB', (128, 128), (185, 143, 111))
    mask = Image.new('L', img.size, 255)
    mask.paste(0, (0, 0, 20, 128))
    img.save(root / 'input.png')
    mask.save(root / 'mask.png')
    with mock.ThreadingHTTPServer(('127.0.0.1', 0), mock.Handler) as server:
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            args = dict(endpoint=f'http://127.0.0.1:{server.server_port}', photo=root / 'input.png',
                        visibility=root / 'mask.png')
            op = 'shaderixel.character.delight_photo_uv'
            invoke(op, root / 'missing', reject=True, **args)
            invoke(op, root / 'remote', reject=True, checkpoint='mock.safetensors',
                   **dict(args, endpoint='http://192.0.2.1:8188'))
            assert not mock.STATE['uploads']
            invoke(op, root / 'photo', checkpoint='mock.safetensors', stylize=True, **args)
            jobs = list(mock.STATE['jobs'].values())
            assert len(jobs) == 3 and jobs[0]['mask'] == ['4', 1]
            assert [j['denoise'] for j in jobs] == [1, .28, .21]
            first, second, third = [mock.STATE['uploads'][j['image']] for j in jobs]
            assert first.getchannel('A').tobytes() == mask.tobytes()
            assert second.getpixel((0, 0)) == (70, 112, 144)
            assert second.getpixel((40, 0)) == (185, 143, 111)
            assert third.getpixel((40, 0)) == (70, 112, 144)
            with Image.open(root / 'photo/1001_Head/Albedo.png') as out:
                assert out.getpixel((40, 0)) == (185, 143, 111)
            # Fully visible UV. The local light-field correction must attenuate
            # directional illumination before the single ComfyUI de-light pass.
            img.paste((105, 63, 31), (0, 0, 64, 128))
            img.save(root / 'input.png')
            Image.new('L', img.size, 255).save(root / 'mask.png')
            invoke(op, root / 'neutral', checkpoint='mock.safetensors', **args)
            assert len(mock.STATE['jobs']) == 4
            corrected = mock.STATE['input']
            assert abs(corrected.getpixel((12, 72))[0] - corrected.getpixel((117, 72))[0]) < 50
        finally:
            server.shutdown()
            thread.join()


with tempfile.TemporaryDirectory() as work:
    root = Path(work) / 'Visage été'
    for style in ('realistic', 'stylized'):
        output = root / style
        pack = invoke(skin, output, style=style, resolution=2048, dna=dict(seed=42, freckles=.6))
        validate(output, pack, 2048, style)
        invoke(skin, output, reject=True)
    invoke(skin, root / 'invalid', reject=True, dna=dict(melanin=-1))
    invoke(skin, root / 'invalid', reject=True, resolution=3000)
    assert not (root / 'invalid').exists()
    invoke('character.generate_skin', root / 'small', resolution=128)
    flat = dict(pore_scale=1.5, primary_color=[.2, .4, .75], pupil_scale=.27)
    nested = dict(skin=dict(poreScale=1.5), eyes=dict(irisPrimary=[.2, .4, .75], pupilScale=.27))
    for label, params in [('flat', flat), ('nested', nested)]:
        invoke(skin, root / label, resolution=128, dna=params)
    for p in (root / 'flat').rglob('*.png'):
        assert p.read_bytes() == (root / 'nested' / p.relative_to(root / 'flat')).read_bytes()
    invoke('character.generate_iris', root / 'iris', style='stylized', resolution=128,
           dna=dict(primary_color=[.2, .4, .75]))
    invoke(skin, root / 'calibration', resolution=128, dna=dict(calibration_uv=True))
    with Image.open(root / 'calibration/1001_Head/Regions0.png') as regions:
        forehead = regions.getchannel('R')
        assert forehead.getpixel((0, 28)) > 240 and forehead.getpixel((64, 28)) == 0
    photo_test(root)
    compose = 'shaderixel.character.export_cychar_textures'
    params = dict(source=root / 'small', head=root / 'photo', eyes=root / 'iris')
    invoke(compose, root / 'assembled', **params)
    for zone, source in [('1001_Head', 'photo'), ('1002_Body', 'small'), ('1003_Eyes', 'iris')]:
        assert (root / 'assembled' / zone / 'Albedo.png').read_bytes() == (
            root / source / zone / 'Albedo.png').read_bytes()
    invoke(compose, root / 'bad', source=root / 'small', eyes=root / 'stylized', reject=True)
    (root / 'iris/1003_Eyes/Normal.png').write_bytes(b'broken')
    invoke(compose, root / 'bad', reject=True, **params)
    assert not (root / 'bad').exists() and not list(root.glob('.sx-character-*'))
print('Character CLI, maps, Unreal Python and local ComfyUI passed')
