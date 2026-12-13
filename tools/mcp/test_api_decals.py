"""Real MCP/CLI parity and non-destructive decals in an isolated editor."""
import argparse
import json
from pathlib import Path
import struct
import tempfile
import zlib

from test_graph_access import run_instance
from test_shaderixel_mcp import provider, wait_for


def marker(file, height=False):
    # Asymmetric registration target. Transparent corners, a ring and a chevron.
    def pixel(x, y):
        r = (x - 128)**2 + (y - 128)**2
        if 110**2 < r < 123**2:
            return bytes((255, 177, 42, 255))
        if 59 < x < 198 and 63 + abs(x - 128) < y < 111 + abs(x - 128):
            return bytes((255, 244, 211, 255))
        if 94 < x < 162 and 158 < y < 181:
            return bytes((255, 177, 42, 255))
        return bytes((17, 35, 44, 230 if r < 110**2 else 0))

    def chunk(key, data):
        return struct.pack('>I', len(data)) + key + data + struct.pack('>I', zlib.crc32(key + data))

    def sample(x, y):
        rgba = pixel(x, y)
        if not height:
            return rgba
        h = 128 if not rgba[3] else 240 if rgba[3] == 255 else 32
        return bytes((h, h, h, 255))
    data = b''.join(b'\0' + b''.join(sample(x, y) for x in range(256)) for y in range(256))
    file.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 256, 256, 8, 6, 0, 0, 0))
                     + chunk(b'IDAT', zlib.compress(data)) + chunk(b'IEND', b''))


def constant_map(path, rgb):
    def chunk(key, data):
        return struct.pack('>I', len(data)) + key + data + struct.pack('>I', zlib.crc32(key + data))
    data = (b'\0' + bytes(rgb)*8)*8
    path.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 8, 8, 8, 2, 0, 0, 0))
                     + chunk(b'IDAT', zlib.compress(data)) + chunk(b'IEND', b''))


def exercise(client, cli, image, dest, lab):
    def call(tool, **params):
        reply = client.tool(tool, **params)
        assert not reply.get('isError'), (tool, str(reply)[:500])
        return reply['structuredContent']

    def reject(op, **params):
        reply = client.tool(op, **params)
        assert reply.get('isError'), op

    ops = {}
    while True:
        page = cli('api.catalog', {'limit': 50, 'offset': len(ops)})
        assert all(r['mcp'] for r in page['items'])
        ops.update({r['alias']: r['id'] for r in page['items']})
        if 'nextOffset' not in page:
            break
        assert len(ops) == page['nextOffset']
    assert len(ops) == page['total']
    for name in ['decal.add', 'decal.publish', 'tool.select', 'action.rotate', 'api.catalog', 'effect.graph_unreal']:
        assert call('api.describe', operation=name)['id'] == ops[name]
    maps = {}
    for role, rgb in (('normal', (128, 124, 255)), ('orm', (255, 82, 46)), ('emissive', (8, 4, 0))):
        file = image.parent / (role + '.png')
        constant_map(file, rgb)
        maps[role] = str(file)
    height = image.parent / 'height.png'
    marker(height, height=True)
    pom = dict(enabled=True, scale=.085, minSteps=7, maxSteps=36)
    reply = call('decal.publish', folder=str(dest / 'Badge'), opacity=.92, directx_normal=True,
                 heightMap=str(height), pom=pom, **maps)
    preset, native = Path(reply['path']), Path(reply['native'])
    assert json.loads(native.read_text())['pom']['maxSteps'] == 36
    published = json.loads(preset.read_text())
    assert published['format'] == 'MeshShade.Decal.1' and abs(published['opacity'] - .92) < .0001
    assert set(published['maps']) == {'base_color', 'normal', 'orm', 'emissive'}
    assert all((preset.parent / name).is_file() for name in published['maps'].values())
    reject('decal.publish', folder=str(preset.parent))
    reject('decal.publish', folder=str(dest / 'Bad'), orm=str(dest / 'absent.png'))
    assert not (dest / 'Bad').exists()
    assert call('api.check', operation='action.rotate', arguments={'op': 1})['writes']
    reject('api.check', operation='action.rotate', arguments={'op': 10})
    assert call('action.rotate', op=2)['action'] == 'rotate'
    assert call('tool.select', id='brush')['active'] == 'brush'
    tools = cli('tool.list', {})
    assert len(tools['items']) >= 47 and tools['active'] == 'brush'
    assert call('api.catalog', kind='tool', query='brush', limit=2)['items']
    print('PASS registry', len(ops), 'operations,', len(tools['items']), 'tools', flush=True)
    call('paint3d.new', mesh='sphere', name='DecalLab', resolution=1024,
         channels=['base_color', 'normal', 'roughness', 'metallic', 'height'])
    reject('paint3d.pom', enabled=True, minSteps=31, maxSteps=4)
    assert not call('paint3d.info')['pom']['enabled']
    assert call('paint3d.pom', enabled=True, scale=.015)['source'] == 'channel'
    assert call('paint3d.pom', heightMap=str(height))['source'] == 'image'
    call('history.undo')
    assert call('paint3d.info')['pom']['source'] == 'channel'
    call('history.redo')
    call('paint3d.camera', preset='front')
    if lab:
        for sample in ['Nadir', 'Caution']:
            item = call('decal.add', path=str(lab / (sample + '.decal.json')))
            assert item['name'] == sample and item['maps'] == ['base_color']
            call('decal.delete', id=item['id'])
        print('PASS MeshShade samples', lab, flush=True)
    bad = image.parent / 'broken.decal.json'
    bad.write_text(json.dumps(dict(published, opacity=2)))
    reject('decal.add', path=str(bad))
    reject('decal.add', path=str(preset), pom=pom)
    common = dict(path=str(native), width=.73, height=.73, depth=.49, roughness=.32, metallic=.18)
    projected = call('decal.add', name='Signal', mode='projected', center=[-.4, 0, -.87],
                     normal=[-.4, 0, -.92], **common)
    mesh = call('decal.add', name='Badge', mode='mesh', center=[.4, 0, -.87], normal=[.4, 0, -.92], **common)
    assert set(mesh['maps']) == set(published['maps']) | {'height'} and abs(projected['opacity'] - .92) < .0001
    assert mesh['pom']['maxSteps'] == 36 and mesh['pom']['enabled']
    reject('decal.update', id=mesh['id'], pom={'minSteps': 64, 'maxSteps': 1})
    reject('decal.update', id=mesh['id'], normal=[0, 0, 0])
    reject('decal.update', id=mesh['id'], opacity=2)
    call('decal.update', id=mesh['id'], rotation=25, opacity=.9, index=0)
    call('decal.delete', id=projected['id'])
    assert len(call('decal.list')['items']) == 1
    call('history.undo')
    items = call('decal.list')['items']
    assert len(items) == 2 and items[0]['rotation'] == 25
    call('document.save', path=str(dest / 'DecalLab.sx3d'))
    full = call('paint3d.export_unreal', folder=str(dest / 'Unreal'))
    model = Path(full['manifest'])
    scene = json.loads(model.read_text(encoding='utf-8'))
    assert 'Height' in [m['role'] for m in scene['textures']]
    assert abs(scene['material']['scalars']['POMScale'] - .015) < .0001
    assert Path(full['decals']).samefile(model.parent / scene['decalManifest'])
    assert all((model.parent / m['file']).read_bytes().endswith(b'IEND\xae\x42\x60\x82') for m in scene['textures'])
    reject('paint3d.export_unreal', folder=str(dest / 'Unreal'))
    print('PASS complete Unreal package', flush=True)
    pack = call('decal.export', folder=str(dest / 'Decals'))
    reject('decal.export', folder=str(dest / 'Decals'))
    path = Path(pack['manifest'])
    entries = json.loads(path.read_text(encoding='utf-8'))['decals']
    assert len(entries) == 2 and entries[0]['image'] == entries[1]['image']
    for e in entries:
        decal = json.loads((path.parent / e['preset']).read_text())
        assert decal['format'] == 'MeshShade.Decal.1' and decal['opacity'] == e['opacity']
        assert decal['maps'] == {k: v for k, v in e['maps'].items() if k != 'height'}
        assert json.loads((path.parent / e['native']).read_text())['maps'] == e['maps'] == entries[0]['maps']
        assert e['triangles'] > 4 and (path.parent / e['obj']).is_file()
        gltf = json.loads((path.parent / e['gltf']).read_text())
        data = (path.parent / gltf['buffers'][0]['uri']).read_bytes()
        assert len(data) == gltf['buffers'][0]['byteLength']
        assert gltf['accessors'][3]['count'] == e['triangles'] * 3
        assert gltf['materials'][0]['alphaMode'] == 'BLEND'
        mat = gltf['materials'][0]
        assert mat['extras']['shaderixelPom']['heightMap'] == e['maps']['height']
        assert mat['pbrMetallicRoughness']['metallicRoughnessTexture'] == mat['occlusionTexture']
        assert len(gltf['images']) == 4 and 'normalTexture' in mat and 'emissiveTexture' in mat
        assert (path.parent / gltf['images'][0]['uri']).is_file()
        vertices = list(struct.iter_unpack('<8f', data[:gltf['bufferViews'][0]['byteLength']]))
        assert all(0 <= v[6] <= 1 and 0 <= v[7] <= 1 for v in vertices)
        assert max(v[2] for v in vertices) - min(v[2] for v in vertices) > .01
    print('PASS curved mesh clipping, UVs and shared PNG', [e['triangles'] for e in entries], flush=True)
    wait_for(lambda: not cli('api.catalog', {'kind': 'menu', 'limit': 1})['indexing'], timeout=55)
    menu = cli('api.catalog', {'kind': 'menu', 'query': 'Explorateur API'})
    assert menu['total'] >= 1, menu
    row = menu['items'][0]
    assert cli(row['operation'], row['arguments'])['dispatched']
    assert not cli('shaderixel.shader_errors', {})['failed']
    print('PASS menu from catalog, API explorer, shaders', flush=True)
    return items


def reopened(client, cli, items):
    saved = cli('decal.list', {})['items']
    assert len(saved[0]['maps']) == 5 and saved[0]['pom']['maxSteps'] == 36
    assert cli('paint3d.info', {})['pom']['source'] == 'image'
    assert [d['id'] for d in items] == [d['id'] for d in saved]
    assert saved[0]['rotation'] == 25 and saved[0]['mode'] == 'mesh'
    for name, args in [('decal.delete', {'id': saved[0]['id']}), ('paint3d.pom', {'enabled': False}), ('action.rotate', {'op': 1}),
                       ('tool.select', {'id': 'hand'}), ('api.check', {'operation': 'tool.select', 'arguments': {'id': 'hand'}})]:
        reply = client.tool(name, **args)
        assert reply.get('isError') and 'AccessDenied' in str(reply), reply
    print('PASS project reload and protected permissions', flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('build', type=Path)
    parser.add_argument('--backend', choices=['d3d12', 'vulkan'], default='d3d12')
    parser.add_argument('--keep', type=Path)
    parser.add_argument('--meshshade-lab', type=Path)
    args = parser.parse_args()
    build = args.build.resolve()
    with tempfile.TemporaryDirectory(prefix='api-decal-', dir=build) as temp, provider() as mock:
        work = Path(temp)
        dest = work
        if args.keep:
            dest = args.keep.resolve()
            dest.mkdir(exist_ok=True)
            assert not any(dest.iterdir()), 'Use an empty output directory'
        image = work / 'marker.png'
        marker(image)
        items = run_instance(build, work, image, mock, args.backend, 'free', 256,
                             lambda c, cli: exercise(c, cli, image, dest, args.meshshade_lab))
        image.unlink()
        (work / 'height.png').unlink()
        if not args.keep:
            for entry in (dest / 'Badge').iterdir():
                entry.unlink()
        run_instance(build, work, dest / 'DecalLab.sx3d', mock, args.backend, 'protected', 1024,
                     lambda c, cli: reopened(c, cli, items))


if __name__ == '__main__':
    main()
