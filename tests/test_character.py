"""Offline end-to-end coverage. No editor, GPU, model service or downloads."""
import ast
import json
import math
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
PACKS = {'generate_skin', 'generate_iris', 'delight_photo_uv', 'export_cychar_textures'}
PHOTOS = {'project_photos', 'flatten_light', 'fill_unseen', 'review', 'derive_maps', 'clean_openings', 'blend_zones', 'update_unreal_textures'}
assert {n.rsplit('.', 1)[1] for n in ops} == PACKS | PHOTOS and len(ops) == len(PACKS | PHOTOS)
assert {2048, 4096, 8192} <= set(ops[skin]['properties']['resolution']['enum'])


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


def call(name, output, reject=None, **args):
    """One of the functions working from aligned photos: its report, or the reason of its refusal."""
    result = subprocess.run(prefix + ['invoke', 'character.' + name, '-'], capture_output=True, timeout=220,
                            input=json.dumps(dict(output=output, **args), default=str).encode())
    if reject:
        assert result.returncode and reject in json.loads(result.stderr)['error']['message'], (reject, result.stderr.decode('utf8'))
        assert not output.exists()
        return
    assert not result.returncode, result.stderr.decode('utf8')
    report = json.loads((output / 'report.json').read_text('utf8'))
    assert report['operation'] == 'shaderixel.character.' + name and report['schema'] == 'shaderixel.skin.report.v1'
    for f in report['files'].values():
        with Image.open(output / f) as im:
            im.load()
    return report


def ball(root):
    """A grey ball of 9 cm and two photos of it. Nothing here comes from a person."""
    n, rows = 48, []
    for j in range(n + 1):
        for i in range(n + 1):
            a, b = (i / n - .5) * 6.2831853, (.5 - j / n) * 3.0
            p = [math.sin(a) * math.cos(b), math.cos(a) * math.cos(b), math.sin(b)]
            rows.append('v %.6f %.6f %.6f\nvt %.6f %.6f\nvn %.6f %.6f %.6f\n' % (*[9 * v for v in p], i / n, 1 - j / n, *p))
    for j in range(n):
        for i in range(n):
            a = j * (n + 1) + i + 1
            rows.append('f %d/%d/%d %d/%d/%d %d/%d/%d\n' % sum(((k,) * 3 for k in (a, a + n + 1, a + 1)), ()))
            rows.append('f %d/%d/%d %d/%d/%d %d/%d/%d\n' % sum(((k,) * 3 for k in (a + 1, a + n + 1, a + n + 2)), ()))
    (root / 'boule.obj').write_text(''.join(rows))
    views = []
    for name, yaw, tint in [('face', 0, 160), ('côté', .9, 150)]:
        Image.new('RGB', (400, 420), (tint, tint * 3 // 4, tint // 2)).save(root / (name + '.png'))
        views.append(dict(name=name, image=name + '.png', size_px=[400, 420], pitch=0, yaw=yaw, roll=.05,
                          px_per_cm=18, centre_px=[205, 208], distance_cm=150))
    (root / 'vues.json').write_text(json.dumps(dict(schema='meshshade.photo_views.v1', units='cm', origin=[0, 0, 0],
                                                    pivot=[0, 0, 0], views=views)), 'utf8')
    return dict(mesh=root / 'boule.obj', mesh_up='z')


def skin_test(root):
    model = ball(root)
    views = dict(views=root / 'vues.json', width=512, height=256)
    report = call('project_photos', root / 'projection', **model, **views)
    assert [v['name'] for v in report['views']] == ['face', 'côté'] and .3 < report['seen_share'] < .8
    with Image.open(root / 'projection/couleur.png') as im:
        assert im.size == (512, 256) and im.info['srgb'] == 0 and im.mode == 'RGB'
        assert all(abs(a - b) <= 1 for a, b in zip(im.getpixel((256, 128)), (160, 120, 80)))
    # The other photo is brought back to the tone of the first one.
    with Image.open(root / 'projection/couleur.png') as im, Image.open(root / 'projection/confiance.png') as sure:
        for x in range(512):
            if sure.convert('I').getpixel((x, 128)) > 60000 or sure.mode == 'L' and sure.getpixel((x, 128)) > 240:
                assert all(abs(a - b) <= 2 for a, b in zip(im.getpixel((x, 128)), (160, 120, 80)))
    call('project_photos', root / 'encore', **model, **views)
    for f in report['files'].values():
        assert (root / 'projection' / f).read_bytes() == (root / 'encore' / f).read_bytes()
    call('project_photos', root / 'refus', reject='vue inconnue', **model, **views, view_weight=dict(dos=1))
    call('project_photos', root / 'refus', reject='hors limites', **model, **views, min_facing=2)
    call('project_photos', root / 'refus', reject='sort entièrement', **model, **views, unit_to_cm=.0001)

    # A shaded ball: both methods run offline, the one following the shape gives the grey back.
    lit = Image.new('RGB', (256, 256))
    for x in range(256):
        a = (((x + .5) / 256) - .5) * 6.2831853
        for y in range(256):
            b = (.5 - (y + .5) / 256) * 3
            light = .5 * (.7 + .3 * (.8 * math.sin(a) * math.cos(b) + .6 * math.cos(a) * math.cos(b)))
            lit.putpixel((x, y), (round(255 * light ** (1 / 2.2)),) * 3)
    lit.save(root / 'ombre.png')
    spread = lambda im: max(v for v in band(im)) - min(v for v in band(im))
    band = lambda im: [im.convert('RGB').getpixel((x, 128))[1] for x in range(8, 248, 8)]
    report = call('flatten_light', root / 'plat', color=root / 'ombre.png', bits=8, **model)
    assert report['method'] == 'shape' and report['correlation_after'] < .3 < .8 < report['correlation_before']
    with Image.open(root / 'plat/couleur.png') as flat:
        assert spread(flat) < 16 < 60 < spread(lit)
    assert call('flatten_light', root / 'grille', color=root / 'ombre.png', method='grid')['method'] == 'grid'
    with Image.open(root / 'grille/couleur.png') as flat:
        assert flat.size == (256, 256) and spread(flat) < spread(lit)
    skin = dict(color=root / 'projection/couleur.png', confidence=root / 'projection/confiance.png', **model)
    report = call('fill_unseen', root / 'pleine', origin=[0, 0, 0], **skin)
    assert abs(report['photo_share'] + report['mirrored_share'] + report['invented_share'] - 1) < 1e-6
    assert report['mirrored_share'] > .05 and report['seam_levels']['worst'] <= 1
    with Image.open(root / 'pleine/couleur.png') as im:
        assert all(all(abs(a - b) <= 6 for a, b in zip(im.getpixel((x, y)), (160, 120, 80))) for x in range(0, 512, 9) for y in range(0, 256, 9))
    call('fill_unseen', root / 'refus', reject='origin', **skin)
    assert call('fill_unseen', root / 'teinte', steps=['tone'], **skin)['mirrored_share'] == 0
    report = call('review', root / 'controle', views=root / 'vues.json', **dict(skin, color=root / 'pleine/couleur.png'))
    assert {c['name'] for c in report['checks']} >= {'color', 'seam', 'empty_skin_share', 'unknown_detail'}
    assert all(c['ok'] == (c['value'] <= c['limit']) for c in report['checks']) and max(v['delta_e'] for v in report['views']) < 1
    with Image.open(root / 'controle/planche.png') as sheet:
        assert sheet.mode == 'RGB' and sheet.width > sheet.height
    # Relief and gloss: 8 bits, flat where the color is even.
    lips = Image.new('L', (512, 256), 0)
    lips.paste(255, (246, 150, 266, 154))
    lips.save(root / 'bouche.png')
    skin['color'] = root / 'pleine/couleur.png'
    report = call('derive_maps', root / 'cartes', opening_masks=dict(mouth=root / 'bouche.png'), **skin)
    assert [(o['name'], o['found_by']) for o in report['openings']] == [('mouth', 'painted')]
    with Image.open(root / 'cartes/relief.png') as im, Image.open(root / 'cartes/brillance.png') as gloss:
        assert (im.mode, gloss.mode, im.size, gloss.size) == ('RGB', 'RGBA', (512, 256), (512, 256))
        assert all(abs(a - b) <= 6 for a, b in zip(im.getpixel((256, 100)), (128, 128, 255)))
        assert gloss.getpixel((256, 100))[0] > 250 and abs(gloss.getpixel((256, 100))[2] - 120) <= 6
    # Lashes and line of the lips, on openings painted on the UVs.
    lids = Image.new('L', (512, 256), 0)
    for x in (236, 268):
        lids.paste(255, (x, 112, x + 8, 116))
    lids.save(root / 'yeux.png')
    masks = dict(eyes=root / 'yeux.png', mouth=root / 'bouche.png')
    cards = dict(normal=root / 'cartes/relief.png', gloss=root / 'cartes/brillance.png')
    bare = {k: v for k, v in skin.items() if k != 'confidence'}
    report = call('clean_openings', root / 'propre', opening_masks=masks, **cards, **bare)
    assert sorted(e['name'] for e in report['eyes']) == ['eye_left', 'eye_right'] and [e['column'] for e in report['closed_eyes']] == [0, 1]
    with Image.open(root / 'propre/oeil_ferme.png') as im, Image.open(root / 'propre/couleur.png') as flat, Image.open(root / 'propre/relief.png') as bump:
        assert (im.mode, im.size, flat.size, bump.size) == ('RGBA', (1024, 512), (512, 256), (512, 256))
    call('clean_openings', root / 'refus', reject='origin', **bare)
    call('clean_openings', root / 'refus', reject='openings', openings=['nez'], **bare)
    # Half of another skin, whose folder is the one clean_openings wrote.
    half = Image.new('L', (512, 256), 0)
    half.paste(255, (0, 0, 200, 256))
    half.save(root / 'moitie.png')
    pair = dict(base=root / 'propre', donors=[dict(zone=str(root / 'moitie.png'), folder=str(root / 'cartes_autre'), weight=1)])
    (root / 'cartes_autre').mkdir()
    for name in ('couleur.png', 'relief.png', 'brillance.png'):
        with Image.open(root / 'propre' / name) as im:
            (im if name != 'couleur.png' else Image.new('RGB', im.size, (150, 100, 80))).save(root / 'cartes_autre' / name)
    report = call('blend_zones', root / 'melange', **pair, **model)
    assert len(report['donors']) == 1 and sorted(report['files']) == ['color', 'gloss', 'normal', 'weights']
    call('blend_zones', root / 'refus', reject='couleur.png', base=root, donors=pair['donors'], **model)
    call('blend_zones', root / 'refus', reject='weight', base=root / 'propre', donors=[dict(folder=str(root / 'propre'), weight=2)], **model)
    unreal_test(root)
    # Light and missing skin without any service. A closed port proves that nothing is asked.
    hidden = Image.new('L', (256, 256), 255)
    hidden.paste(0, (0, 0, 60, 256))
    hidden.save(root / 'vu.png')
    offline = dict(photo=root / 'ombre.png', visibility=root / 'vu.png', ai=False, endpoint='http://127.0.0.1:9')
    for name, extra in [('sans_modele', {}), ('modele', model)]:
        pack = invoke('shaderixel.character.delight_photo_uv', root / name, **offline, **extra)
        with Image.open(root / name / '1001_Head/Albedo.png') as flat:
            assert flat.size == (256, 256) and min(flat.getpixel((20, 128))) > 90 and spread(flat) < spread(lit) * (.4 if extra else 1)
    invoke('shaderixel.character.delight_photo_uv', root / 'refus', reject=True, stylize=True, **offline)
    call('flatten_light', root / 'refus', reject='mesh', color=root / 'ombre.png')
    call('flatten_light', root / 'refus', reject='Zone inconnue', color=root / 'ombre.png', origin=[0, 0, 0], features=['genou'], **model)


def unreal_test(root):
    """The folder prepared for Unreal. tools/test_unreal_textures.py runs it in the real editor."""
    names = dict(schema='shaderixel.unreal_textures.v1', folder='/Game/Peau',
                 maps=dict(color=dict(asset='T_Photo', srgb=True), normal=dict(asset='T_Pores', srgb=False), body=dict(asset='T_Corps', srgb=True)))

    def table(name, **change):
        (root / name).write_text(json.dumps(dict(names, **change)), 'utf8')
        return root / name
    skin, relief = root / 'propre/couleur.png', root / 'propre/relief.png'
    good = dict(names=table('noms.json'), maps=dict(color=dict(file=skin, alpha=root / 'yeux.png'), normal=relief))
    report = call('update_unreal_textures', root / 'unreal', **good)
    assert report['left_alone'] == ['body'] and report['files'] == dict(color='textures/T_Photo.png', normal='textures/T_Pores.png')
    # An 8-bit map is copied as it is; a 16-bit one is rounded, for Unreal would read it as linear light.
    assert (root / 'unreal/textures/T_Pores.png').read_bytes() == relief.read_bytes()
    with Image.open(root / 'unreal/textures/T_Photo.png') as im, Image.open(root / 'yeux.png') as alpha, Image.open(skin) as before:
        assert im.mode == 'RGBA' and im.getchannel('A').tobytes() == alpha.tobytes()
        assert all(abs(a - b) <= 1 for a, b in zip(im.getpixel((256, 100)), before.getpixel((256, 100))))
    source = (root / 'unreal/Textures.py').read_text('utf8')
    compile(source, 'Textures.py', 'exec')
    assert str(root) not in source and 'nullrhi' in source
    undo = subprocess.run([sys.executable, str(root / 'unreal/Textures.py'), '--revert'], capture_output=True)
    assert undo.returncode == 1 and b'never used' in undo.stderr
    call('update_unreal_textures', root / 'refus', reject='gloss', names=good['names'], maps=dict(gloss=relief))
    call('update_unreal_textures', root / 'refus', reject='dossier Unreal', names=table('a.json', folder='/Game/../x'), maps=good['maps'])
    call('update_unreal_textures', root / 'refus', reject='srgb doit', names=table('b.json', maps=dict(normal=dict(asset='T_Pores', srgb=True))), maps=dict(normal=relief))
    call('update_unreal_textures', root / 'refus', reject='shaderixel.unreal_textures.v1', names=table('c.json', schema='autre'), maps=good['maps'])
    call('update_unreal_textures', root / 'refus', reject='refusé', names=table('d.json', maps=dict(normal=dict(asset="T'+x", srgb=False))), maps=dict(normal=relief))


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
    (root / 'peau').mkdir()
    skin_test(root / 'peau')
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
print('Character CLI, maps, photo skin, Unreal Python and local ComfyUI passed')
