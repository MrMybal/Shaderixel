"""What a model and a project carry: vertex colors, UV sets, expected maps, height, light files, calls without an editor.

    python tools/mcp/test_model_data.py [folder of Shaderixel.exe] [--vulkan]

Runs in private hidden Shaderixels (Windows). The open editor is not touched.
"""
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT/'sdk'/'python'))
sys.dont_write_bytecode = True
from shaderixel import Shaderixel, ShaderixelError  # noqa: E402

failures = []


def check(ok, text):
    print(('ok    ' if ok else 'FAILED ') + text)
    if not ok:
        failures.append(text)


def refused(call, **args):
    try:
        call(**args)
    except ShaderixelError as error:
        return error
    return None


def fbx(path, colors=True):
    """ASCII FBX: a square of 1 m, vertex colors, UVs over the whole tile and a second set in one quarter of it."""
    def layer(kind, index, name, values, per):
        text = ','.join(f'{v:g}' for v in values)
        order = ','.join(str(i) for i in range(4))
        field, table = {'UV': ('UV', 'UVIndex'), 'Color': ('Colors', 'ColorIndex')}[kind]
        return (f'  LayerElement{kind}: {index} {{\n   Version: 101\n   Name: "{name}"\n   MappingInformationType: "ByPolygonVertex"\n'
                f'   ReferenceInformationType: "IndexToDirect"\n   {field}: *{len(values)} {{\n    a: {text}\n   }}\n   {table}: *4 {{\n    a: {order}\n   }}\n  }}\n')
    square = [0, 0, 1, 0, 1, 1, 0, 1]
    body = layer('UV', 0, 'UVMap', square, 2) + layer('UV', 1, 'Lightmap', [v/2 for v in square], 2)
    if colors:
        body += layer('Color', 0, 'Wear', [1, 0, 0, 1, 0, 1, 0, .75, 0, 0, 1, .5, 1, 1, 1, .25], 4)
    layers = ''.join(f'   LayerElement:  {{\n    Type: "LayerElement{k}"\n    TypedIndex: 0\n   }}\n' for k in (['UV', 'Color'] if colors else ['UV']))
    path.write_text(f'''; FBX 7.4.0 project file
FBXHeaderExtension:  {{
 FBXHeaderVersion: 1003
 FBXVersion: 7400
}}
GlobalSettings:  {{
 Version: 1000
 Properties70:  {{
  P: "UpAxis", "int", "Integer", "",1
  P: "UpAxisSign", "int", "Integer", "",1
  P: "FrontAxis", "int", "Integer", "",2
  P: "FrontAxisSign", "int", "Integer", "",1
  P: "CoordAxis", "int", "Integer", "",0
  P: "CoordAxisSign", "int", "Integer", "",1
  P: "UnitScaleFactor", "double", "Number", "",100
 }}
}}
Objects:  {{
 Geometry: 1001, "Geometry::Square", "Mesh" {{
  Vertices: *12 {{
   a: 0,0,0,1,0,0,1,1,0,0,1,0
  }}
  PolygonVertexIndex: *4 {{
   a: 0,1,2,-4
  }}
  GeometryVersion: 124
{body}  Layer: 0 {{
   Version: 100
{layers}  }}
  Layer: 1 {{
   Version: 100
   LayerElement:  {{
    Type: "LayerElementUV"
    TypedIndex: 1
   }}
  }}
 }}
 Model: 1002, "Model::Square", "Mesh" {{
  Version: 232
 }}
}}
Connections:  {{
 C: "OO",1002,0
 C: "OO",1001,1002
}}
''', encoding='ascii')
    return path


def gltf_attribute(model, name):
    """Values of an attribute of the first primitive."""
    data = json.loads(model.read_text(encoding='utf-8'))
    index = data['meshes'][0]['primitives'][0]['attributes'].get(name)
    if index is None:
        return data, None
    accessor = data['accessors'][index]
    view = data['bufferViews'][accessor['bufferView']]
    raw = (model.parent/data['buffers'][view['buffer']]['uri']).read_bytes()
    width = {'VEC2': 2, 'VEC3': 3, 'VEC4': 4}[accessor['type']]
    start = view.get('byteOffset', 0) + accessor.get('byteOffset', 0)
    return data, np.array([struct.unpack_from(f'<{width}f', raw, start + i*view['byteStride']) for i in range(accessor['count'])])


def models(sx, out):
    names = {o['name'] for o in sx.operations()}
    check(any(n.endswith('surface_generate') for n in names) and len(names) > 100, f'{len(names)} operations listed by the Python module')
    colored, plain = fbx(out/'colored.fbx'), fbx(out/'plain.fbx', colors=False)

    seen = sx.paint3d.check_source(path=str(colored), expected=['baseColor', 'height', 'color0'])
    check(seen['color0'] == 'rgba' and seen['uvSets'] == ['UVMap', 'Lightmap'], f"FBX read: colors {seen['color0']}, UV sets {seen['uvSets']}")
    check(not seen['complete'] and [m['map'] for m in seen['missing']] == ['baseColor', 'height'], f"expected maps: missing {[m['map'] for m in seen['missing']]}")
    check(sx.paint3d.check_source(path=str(plain))['color0'] == 'missing', 'an FBX without colors says so')
    check(sx.paint3d.check_source(path=str(colored), expected=['color0'])['complete'], 'expected list met')

    first = sx.paint3d.check_source(path=str(colored))['materials'][0]
    second = sx.paint3d.check_source(path=str(colored), uvSet=1)['materials'][0]
    check(np.allclose(first['uvMax'], [1, 1]) and abs(second['uvMax'][0] - .5) < 1e-5, f"UV set 0 to {first['uvMax']}, set 1 to {second['uvMax']}")
    error = refused(sx.paint3d.new, mesh='file', path=str(colored), uvSet=2)
    check(error and 'Lightmap' in error.message, 'a missing UV set is refused and the sets are named')

    sx.paint3d.new(mesh='file', path=str(colored), uvSet=1, resolution=1024, name='Set1', channels=['baseColor', 'roughness', 'metallic', 'normal', 'ao', 'height', 'user0'])
    info = sx.paint3d.info()
    check(info['uv'].get('set') == 1 and info['color0'] == 'rgba', 'project on the second UV set, colors kept')

    # Colors of the file, then masks of the project, down to the glTF.
    r = sx.paint3d.export_gltf(folder=str(out/'kept'), unitToCm=100, vertexColors=True)
    data, colors = gltf_attribute(Path(r['model']), 'COLOR_0')
    want = {(1, 0, 0, 1), (0, 1, 0, .75), (0, 0, 1, .5), (1, 1, 1, .25)}
    check(colors is not None and {tuple(np.round(c, 3)) for c in colors} == want, 'colors of the FBX found again in the glTF')
    r = sx.paint3d.export_gltf(folder=str(out/'plain'), unitToCm=100)
    check('not written' in str(r.get('vertexColors')), 'colors of a source file are announced, not written unasked')

    ramp = [{'id': 'ramp', 'code': 'float4 Effect(EffectContext c) { return float4(c.uv.xxx, 1); }'}]
    sx.paint3d.procedural(nodes=ramp, outputs={'baseColor': '#808080', 'user0': {'node': 'ramp', 'component': 'r'}, 'height': {'node': 'ramp', 'component': 'r'}}, depthMm=5, size=100)
    v = sx.paint3d.vertex_colors(r={'source': 'channel:user0', 'high': .5, 'role': 'edge wear'}, g={'source': 'elevation', 'role': 'dust'}, b=.25, a={'source': 'keep'})
    check(abs(v['components']['r']['max'] - 1) < .02 and v['components']['r']['min'] < .02 and v['components']['b']['mean'] == .25, f"masks at the vertices: {v['components']['r']}")
    r = sx.paint3d.export_gltf(folder=str(out/'masks'), unitToCm=100)
    data, colors = gltf_attribute(Path(r['model']), 'COLOR_0')
    _, uv = gltf_attribute(Path(r['model']), 'TEXCOORD_0')
    check(colors is not None and np.abs(colors[:, 0] - uv[:, 0]*2).max() < .02, 'red follows the painted channel at each vertex')
    check(data['meshes'][0]['extras']['vertexColors']['r']['role'] == 'edge wear', 'roles written in the glTF')
    check({round(float(a), 2) for a in colors[:, 3]} == {1, .75, .5, .25}, 'alpha kept from the file')
    check(refused(sx.paint3d.vertex_colors, r={'source': 'convexity'}).code == 'NotReady', 'baked masks ask for the bake first')

    # Height delivered to Unreal although the parallax is off.
    r = sx.paint3d.export_unreal(folder=str(out/'unreal'), name='Square')
    folder = out/'unreal'
    described = json.loads(next(folder.rglob('*.sxmat.json')).read_text(encoding='utf-8'))
    height = next(folder.rglob('*_Height.png'), None)
    check(height is not None and Image.open(height).mode.startswith('I'), 'Unreal export: Height in 16-bit gray with POM off')
    check(described['height']['depthMm'] == 5 and any('POM is off' in w for w in described['warnings']), 'and the reason is written')
    check(described['vertexColors']['g']['role'] == 'dust', 'roles of the vertex colors in the description')

    # The template chosen at the creation is the one exported (Unreal here), not Unity.
    names = {Path(f).stem.split('_')[-1] for f in sx.paint3d.export(folder=str(out/'default'), name='D')['files']}
    check('ORM' in names, f'default export uses the template of the project: {sorted(names)}')


def files(sx, out):
    sx.paint3d.new(mesh='plane', resolution=2048, name='Light', channels=['baseColor', 'roughness', 'metallic', 'normal', 'ao', 'height'])
    channels = ('roughness', 'height', 'ao', 'baseColor')
    measure = lambda: {c: sx.paint3d.export_map(channel=c) for c in channels}  # noqa: E731
    apart = lambda a, b: max(abs(a[c][k] - b[c][k]) for c in channels for k in ('min', 'max', 'mean'))  # noqa: E731
    # Hand work in the way of the recipe: paint below it, then a hole in its mask that shows this paint.
    sx.paint3d.camera(yaw=0, pitch=1.3, distance=2.2)
    sx.paint3d.stroke(points=[[.4, .5], [.6, .5]], diameter=200)
    sx.paint3d.procedural(recipe='facade_brick')
    whole = measure()
    sx.paint3d.stroke(points=[[.45, .5], [.55, .5]], diameter=120, erase=True)
    before = measure()
    check(apart(whole, before) > 1e-3, f'a hole painted in the mask of the material shows ({apart(whole, before):.4f})')
    full, light = out/'full.sx3d', out/'light.sx3d'
    sx.document.save(path=str(full))
    sx.document.save(path=str(light), compact=True)
    a, b = full.stat().st_size, light.stat().st_size
    check(b < a/3, f'light file {b/1e6:.1f} MB, full file {a/1e6:.1f} MB')
    for file in (light, full):
        sx.document.open(path=str(file))
        worst = apart(measure(), before)
        check(worst < 1e-3, f'{file.stem} file opened again: same values (largest difference {worst:.6f})')
        check(abs(sx.paint3d.info()['relief']['depthMm'] - 12) < 1e-6, f'{file.stem} file keeps the depth in mm')


def headless(app, out):
    cli = [str(Path(app)/'ShaderixelCli.exe'), '--headless']
    script = {'steps': [
        {'id': 'wall', 'op': 'surface.generate', 'args': {'recipe': 'facade_ashlar', 'width': 256, 'folder': str(out/'cli'), 'name': 'Wall'}},
        {'id': 'again', 'op': 'surface.generate', 'args': {'recipe': '$wall.recipeFile', 'folder': str(out/'cli2'), 'width': '$wall.width', 'name': 'Again'}}]}
    (out/'steps.json').write_text(json.dumps(script), encoding='utf-8')
    r = subprocess.run([*cli, 'run', '@' + str(out/'steps.json')], capture_output=True, text=True, encoding='utf-8', timeout=120)
    result = json.loads(r.stdout)['results'] if not r.returncode else {}
    check(len(result) == 2 and all(Path(f).is_file() for f in result['again']['files']), 'steps run without an editor ' + r.stderr[:200])
    r = subprocess.run([*cli, 'invoke', 'surface.recipes', '{"query":"facade"}'], capture_output=True, text=True, encoding='utf-8', timeout=120)
    check(not r.returncode and len(json.loads(r.stdout)['recipes']) >= 5, 'one call without an editor ' + r.stderr[:200])
    script['steps'][1]['args']['recipe'] = '$wall.nothing'
    r = subprocess.run([*cli, 'run', json.dumps(script).replace('cli', 'cli3')], capture_output=True, text=True, encoding='utf-8', timeout=120)
    check(r.returncode and 'again' in r.stderr, 'a wrong reference names its step')


if __name__ == '__main__':
    vulkan = '--vulkan' in sys.argv
    app = next((a for a in sys.argv[1:] if not a.startswith('--')), ROOT/'build'/'Release')
    with tempfile.TemporaryDirectory(prefix='sx-model-') as folder:
        work = Path(folder)
        with Shaderixel(app, vulkan=vulkan, timeout=120) as worker:
            models(worker, work)
            files(worker, work)
        headless(app, work)
    print(f'{len(failures)} failure(s)')
    sys.exit(bool(failures))
