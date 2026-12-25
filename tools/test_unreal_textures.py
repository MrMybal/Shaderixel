"""Tests shaderixel.character.update_unreal_textures in real Unreal projects, without a window (-nullrhi).

    python tools/test_unreal_textures.py [5.5 5.8 ...]

A small project is made for each version in build/ue/textures, with three textures (color with alpha,
normal map, masks) used by a material. Their content is replaced, then checked: pixels, settings, links,
refusals that change nothing, and the way back. UNREAL_ROOT tells where the UE_x.y folders are.
"""
import concurrent.futures
import hashlib
import json
import os
import shutil
import subprocess
import sys

from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CLI = os.environ.get('SHADERIXEL_CLI', os.path.join(ROOT, 'build', 'Release', 'ShaderixelCli.exe' if os.name == 'nt' else 'ShaderixelCli'))
ENGINES = os.environ.get('UNREAL_ROOT', 'G:/UnrealEngine')
SCHEMA = 'shaderixel.unreal_textures.v1'
NAMES = {'color': ('T_Photo', True), 'normal': ('T_Pores', False), 'gloss': ('T_Film', False), 'body': ('T_Corps', True)}

SETUP = '''
import os, unreal
here = os.path.dirname(os.path.abspath(__file__))
tools = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
tc, group = unreal.TextureCompressionSettings, unreal.TextureGroup
want = {'T_Photo': dict(srgb=True, compression_settings=tc.TC_DEFAULT, lod_group=group.TEXTUREGROUP_CHARACTER, never_stream=True, address_x=unreal.TextureAddress.TA_CLAMP),
        'T_Pores': dict(srgb=False, compression_settings=tc.TC_NORMALMAP, lod_group=group.TEXTUREGROUP_CHARACTER_NORMAL_MAP, adjust_saturation=.9),
        'T_Film': dict(srgb=False, compression_settings=tc.TC_MASKS, lod_group=group.TEXTUREGROUP_CHARACTER_SPECULAR, max_texture_size=128)}
mat = tools.create_asset('M_Skin', '/Game/Peau', unreal.Material, unreal.MaterialFactoryNew())
for i, (name, props) in enumerate(sorted(want.items())):
    task = unreal.AssetImportTask()
    for k, v in dict(filename=os.path.join(here, 'old', name + '.png'), destination_path='/Game/Peau', destination_name=name, automated=True, replace_existing=True,
                     save=False, factory=unreal.TextureFactory()).items():
        task.set_editor_property(k, v)
    tools.import_asset_tasks([task])
    tex = eal.load_asset('/Game/Peau/' + name)
    for k, v in props.items():
        tex.set_editor_property(k, v)
    eal.save_loaded_asset(tex, False)
    node = unreal.MaterialEditingLibrary.create_material_expression(mat, unreal.MaterialExpressionTextureSample, 0, 200 * i)
    node.set_editor_property('texture', tex)
eal.save_loaded_asset(mat, False)
'''
CHECK = '''
import io, json, os, unreal
here = os.path.dirname(os.path.abspath(__file__))
eal = unreal.EditorAssetLibrary
out = {'links': sorted(str(p) for p in eal.find_package_referencers_for_asset('/Game/Peau/T_Photo', True))}
for name in ('T_Photo', 'T_Pores', 'T_Film'):
    tex = eal.load_asset('/Game/Peau/' + name)
    task = unreal.AssetExportTask()
    for k, v in dict(object=tex, filename=os.path.join(here, 'seen', name + '.tga'), automated=True, prompt=False, replace_identical=True, exporter=unreal.TextureExporterTGA()).items():
        task.set_editor_property(k, v)
    unreal.Exporter.run_asset_export_task(task)
    out[name] = dict((k, str(tex.get_editor_property(k))) for k in ('srgb', 'compression_settings', 'lod_group', 'never_stream', 'address_x', 'max_texture_size', 'adjust_saturation'))
    out[name]['size'] = [tex.blueprint_get_size_x(), tex.blueprint_get_size_y()]
with io.open(os.path.join(here, 'seen.json'), 'w', encoding='utf8') as f:
    f.write(u'' + json.dumps(out))
'''


def digest(path):
    with open(path, 'rb') as f:
        return hashlib.sha256(f.read()).hexdigest()


def pattern(size, mode, step):
    """Large flat squares: their colors survive any export."""
    im = Image.new(mode, size)
    for y in range(0, size[1], 32):
        for x in range(0, size[0], 32):
            im.paste(tuple((x // 32 * 37 + y // 32 * 61 + c * 83 + step) % 200 + 28 for c in range(len(mode))), (x, y, x + 32, y + 32))
    return im


def editor(ver):
    folder = os.path.join(ENGINES, 'UE_' + ver, 'Engine', 'Binaries', 'Win64')
    return next((p for p in (os.path.join(folder, n) for n in ('UnrealEditor-Cmd.exe', 'UE4Editor-Cmd.exe')) if os.path.isfile(p)), None)


def test(ver):
    exe = editor(ver)
    if not exe:
        return 'not installed'
    top = os.path.join(ROOT, 'build', 'ue', 'textures', ver)
    shutil.rmtree(top, ignore_errors=True)
    for d in ('old', 'new', 'seen', 'Content'):
        os.makedirs(os.path.join(top, d))
    project = os.path.join(top, 'Peau.uproject')
    with open(project, 'w') as f:
        json.dump({'FileVersion': 3, 'EngineAssociation': ver, 'Plugins': [{'Name': n, 'Enabled': True} for n in ('PythonScriptPlugin', 'EditorScriptingUtilities')]}, f)
    env = {k: v for k, v in os.environ.items() if k.lower() != 'nodefaultcurrentdirectoryinexepath'}

    def unreal(name, code):
        path = os.path.join(top, name + '.py')
        with open(path, 'w') as f:
            f.write(code)
        subprocess.run([exe, project, '-run=pythonscript', '-script=' + path, '-unattended', '-nosplash', '-nullrhi', '-nopause', '-nosound', '-abslog=' + os.path.join(top, name + '.log')],
                       env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=1800)

    def files():
        return {n: digest(os.path.join(top, 'Content', 'Peau', n + '.uasset')) for n in ('M_Skin', 'T_Photo', 'T_Pores', 'T_Film')}

    def prepare(out, maps, reject=None, **extra):
        r = subprocess.run([CLI, '--headless', 'invoke', 'character.update_unreal_textures', '-'], capture_output=True,
                           input=json.dumps(dict(names=os.path.join(top, 'noms.json'), maps=maps, output=os.path.join(top, out), **extra)).encode())
        assert not r.returncode, r.stderr.decode('utf8', 'replace')
        return os.path.join(top, out, 'Textures.py')

    def run(script, *args):
        r = subprocess.run([sys.executable, script] + list(args), capture_output=True, env=os.environ, timeout=1800)
        return r.returncode, (r.stdout + r.stderr).decode('utf8', 'replace')

    size, small = (512, 256), (256, 256)
    for name, mode, where in (('T_Photo', 'RGBA', size), ('T_Pores', 'RGB', small), ('T_Film', 'RGBA', small)):
        pattern(where, mode, 0).save(os.path.join(top, 'old', name + '.png'))
        pattern(where, mode, 90).save(os.path.join(top, 'new', name + '.png'))
    new = {k: os.path.join(top, 'new', v[0] + '.png') for k, v in NAMES.items()}
    with open(os.path.join(top, 'noms.json'), 'w') as f:
        json.dump({'schema': SCHEMA, 'folder': '/Game/Peau', 'maps': {k: {'asset': a, 'srgb': s} for k, (a, s) in NAMES.items()}}, f)
    unreal('setup', SETUP)
    first = files()

    # Refusals: a missing texture, another size, a lost alpha. Nothing moves, not even the maps that were right.
    pattern(small, 'RGB', 5).save(os.path.join(top, 'new', 'petit.png'))
    code, text = run(prepare('refus', dict(color=os.path.join(top, 'new', 'petit.png'), normal=new['normal'], body=new['color'])), '--project', project, '--engine', os.path.join(ENGINES, 'UE_' + ver))
    assert code and 'Nothing was changed' in text and 'no such texture' in text and '256x256 in the new map' in text, text
    assert 'alpha' in text or ver.startswith('4'), text  # UE 4 cannot tell
    assert files() == first, 'a refusal changed a file'

    # The color comes in two files: the skin alone, and the old texture for its alpha.
    Image.open(new['color']).convert('RGB').save(os.path.join(top, 'new', 'peau.png'))
    script = prepare('sortie', dict(color=dict(file=os.path.join(top, 'new', 'peau.png'), alpha=new['color']), normal=new['normal'], gloss=new['gloss']))
    code, text = run(script, '--project', project, '--engine', os.path.join(ENGINES, 'UE_' + ver))
    assert not code, text
    second = files()
    assert second['M_Skin'] == first['M_Skin'] and all(second[n] != first[n] for n in ('T_Photo', 'T_Pores', 'T_Film')), 'the material must stay and the textures change'
    unreal('check', CHECK)
    with open(os.path.join(top, 'seen.json')) as f:
        seen = json.load(f)
    assert any(p.startswith('/Game/Peau/M_Skin') for p in seen['links']), seen['links']
    photo, pores, film = (seen[n] for n in ('T_Photo', 'T_Pores', 'T_Film'))
    assert photo['srgb'] == 'True' and 'CHARACTER' in photo['lod_group'] and photo['never_stream'] == 'True' and 'CLAMP' in photo['address_x'] and photo['size'] == list(size), photo
    assert pores['srgb'] == 'False' and 'NORMALMAP' in pores['compression_settings'] and abs(float(pores['adjust_saturation']) - .9) < 1e-4 and pores['size'] == list(small), pores
    assert film['srgb'] == 'False' and 'MASKS' in film['compression_settings'] and film['max_texture_size'] == '128', film
    for name in ('T_Photo', 'T_Pores', 'T_Film'):
        a, b = Image.open(os.path.join(top, 'new', name + '.png')), Image.open(os.path.join(top, 'seen', name + '.tga'))
        channels = 4 if name != 'T_Pores' and b.mode == 'RGBA' else 3
        for x in range(16, a.width, 32):
            for y in range(16, a.height, 32):
                p, q = a.getpixel((x, y)), b.getpixel((x, y))
                assert p[:channels] == q[:channels], (name, x, y, p, q)

    # Twice is allowed, a later change is respected, and everything can go back.
    code, text = run(script, '--revert')
    assert not code and files() == first, text
    shutil.copy2(os.path.join(top, 'Content', 'Peau', 'T_Pores.uasset'), os.path.join(top, 'Content', 'Peau', 'T_Film.uasset'))
    code, text = run(script, '--revert')
    assert code and 'changed since' in text, text
    code, text = run(script, '--revert', '--force')
    assert not code and files() == first, text
    return 'ok'


def main():
    vers = sys.argv[1:] or ['5.5']

    def one(ver):
        try:
            return test(ver)
        except AssertionError as e:
            return 'FAILED: ' + str(e)[-1500:]
    with concurrent.futures.ThreadPoolExecutor(3) as pool:
        results = list(pool.map(one, vers))
    for ver, result in zip(vers, results):
        print('UE %-5s %s' % (ver, result))
    return any(r != 'ok' for r in results)


if __name__ == '__main__':
    sys.exit(main())
