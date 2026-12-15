"""Exercise raster previews and safe material delivery through a real MCP/CLI instance."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import tempfile
import sys
import time

from test_api_decals import marker
from test_graph_access import run_instance
from test_shaderixel_mcp import provider


def fingerprint(folder):
    return {f.name: hashlib.sha256(f.read_bytes()).digest() for f in folder.iterdir() if f.is_file()}


def minimize_fixture(pid):
    import ctypes as ct
    from ctypes import wintypes as wt
    user = ct.windll.user32
    windows = []

    @ct.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def collect(hwnd, _):
        owner = wt.DWORD()
        user.GetWindowThreadProcessId(hwnd, ct.byref(owner))
        name = ct.create_unicode_buffer(256)
        user.GetClassNameW(hwnd, name, len(name))
        if owner.value == pid and user.IsWindowVisible(hwnd) and name.value == 'ShaderixelWindow':
            windows.append(hwnd)
        return True

    for _ in range(500):
        user.EnumWindows(collect, 0)
        if windows:
            break
        time.sleep(.025)
    assert windows, pid
    for window in windows:
        user.ShowWindowAsync(window, 6)
    for _ in range(100):
        if all(user.IsIconic(window) for window in windows):
            return
        time.sleep(.02)
    raise AssertionError('Fixture did not minimize')


def exercise(client, cli, work, dest, study):
    def call(op, **params):
        reply = client.tool(op, **params)
        assert not reply.get('isError'), (op, str(reply)[:500])
        return reply['structuredContent']

    def reject(op, code, **params):
        reply = client.tool(op, **params)
        assert reply.get('isError') and code in json.dumps(reply), (op, str(reply)[:500])

    if sys.platform == 'win32':
        minimize_fixture(cli.pid)
    status = cli('api.status', {})
    assert status['phase'] == 'idle' and not status['busy'], status
    if sys.platform == 'win32':
        assert status['minimized'], status
    assert status['ready'] and status['documentOpen'] and not status['paint3d'], status
    ops = call('api.catalog', kind='operation', limit=1)
    schema = call('api.describe', operation='paint3d.preview')
    assert 'file' in schema['outputSchema']['properties'] and 'reference' in schema['mcpOutputSchema']['properties']
    assert 'settings' in schema['outputSchema']['properties']
    assert ops['total'] == ops['operationCount'] == status['operationCount'] and ops['aliasCount'] > 0, ops
    height = work / 'height.png'
    if study:
        textures = study / 'Textures'
        source = (textures / 'S06_Grille.obj').read_text(encoding='utf-8-sig')
        height = textures / 'T_S06_Grille_H.png'
    else:
        marker(height, height=True)
        source = """v 0 -1 1
v 0 -1 -1
v 0 1 -1
v 0 1 1
vt 0 0
vt 1 0
vt 1 1
vt 0 1
f 1/1 2/2 3/3
f 1/1 3/3 4/4
"""

    for tiled, name in enumerate(('bounded', 'tiled')):
        mesh = work / (name + '.obj')
        lines = []
        for line in source.splitlines():
            if tiled and line.startswith('vt '):
                fields = line.split()
                fields[1] = str(float(fields[1]) + 2.0)
                line = ' '.join(fields)
            lines.append(line)
        mesh.write_text('\n'.join(lines) + '\n', encoding='utf-8')
        reject('paint3d.new', 'InvalidParameters', mesh='file', path=str(mesh), preserveUvs=True, perTile=True)
        call('paint3d.new', mesh='file', name=name, path=str(mesh), resolution=1024, autoUv=False, preserveUvs=bool(tiled))
        assert call('api.status')['paint3d']
        page = call('api.catalog', kind='all', limit=1)
        assert sum(page['countsByKind'].values()) == page['total'] and page['countsByKind']['operation'] == ops['total']
        call('paint3d.camera', yaw=.69, pitch=.26, quality=2, wireframe=True)
        call('paint3d.pom', enabled=True, heightMap=str(height), scale=.00549, minSteps=8, maxSteps=28)
        before = call('paint3d.info')
        print(name, before['uv'], before['camera'], flush=True)
        assert before['uv']['outside01'] == bool(tiled)
        reject('paint3d.preview', 'InvalidParameters', width=8)
        reject('paint3d.export_unreal', 'InvalidParameters', folder='relative')
        images = []
        for i, active in enumerate((True, False, True)):
            view = call('paint3d.preview', width=960, height=480 if study else 960, yaw=1.04, pitch=.32,
                        distance=2.2 if study else 3.2, quality=1, exposure=0, parallax=active)
            settings = view['settings']
            assert settings['pom']['source'] == 'image' and settings['parallax'] == active
            assert settings['pom']['active'] == active and not settings['camera']['wireframe'], settings
            assert settings['uv'] == before['uv'] and settings['camera']['quality'] == 1
            image = dest / f'{name}-{i}.png'
            cli.download(view['reference']['uri'], image)
            data = image.read_bytes()
            assert data[:8] == b'\x89PNG\r\n\x1a\n' and struct.unpack('>II', data[16:24]) == (960, 480 if study else 960)
            images.append(data)
        assert call('paint3d.info')['camera'] == before['camera']
        assert images[0] == images[2] and images[0] != images[1], [len(b) for b in images]
        folder = dest / name
        folder.mkdir()
        result = call('paint3d.export_unreal', folder=str(folder) + '/')
        assert Path(result['folder']) == folder and not result['materialOnly'], result
        assert ('_POM_Tiled' if tiled else '_POM_HQ') in result['expectedParent'], result
        assert result['normalConvention'] == 'DirectX' and result['uv']['addressing'] == ('repeat' if tiled else 'bounded')
        assert Path(result['manifest']).is_file() and list(folder.glob('*.obj'))
        assert len(list(folder.glob('*.png'))) == 4 and list(folder.glob('*.sxue.json'))
        original = fingerprint(folder)
        reject('paint3d.export_unreal', 'AlreadyExists', folder=str(folder))
        reject('paint3d.export_unreal', 'AlreadyExists', folder=result['manifest'])
        second = cli('paint3d.export_unreal', dict(folder=str(folder), onConflict='newRevision', materialOnly=True))
        revision = dest / (name + '_2')
        assert Path(second['folder']) == revision and second['materialOnly'], second
        manifest = json.loads(Path(second['manifest']).read_text(encoding='utf-8'))
        assert 'mesh' not in manifest and 'decalManifest' not in manifest and not list(revision.glob('*.obj'))
        assert manifest['material']['expectedParent'] == result['expectedParent']
        assert fingerprint(folder) == original and not list(dest.glob('sx-decal-*'))
        if tiled:
            third = call('paint3d.export_unreal', folder=str(folder), onConflict='newRevision')
            assert Path(third['folder']) == dest / (name + '_3') and fingerprint(folder) == original
        print('PASS preview, UV, conflict, material, catalog', name, ops['total'], page['total'], flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('build', type=Path)
    parser.add_argument('--backend', choices=['d3d12', 'vulkan'], default='d3d12')
    parser.add_argument('--study', type=Path, help='Optional Sas06 directory containing Textures')
    parser.add_argument('--keep', type=Path, help='New directory for renders and packages')
    args = parser.parse_args()
    build = args.build.resolve()
    with tempfile.TemporaryDirectory(prefix='delivery-', dir=build) as temp, provider() as mock:
        work = Path(temp)
        image = work / 'start.png'
        marker(image)
        dest = args.keep.resolve() if args.keep else work / 'out'
        dest.mkdir()
        run_instance(build, work, image, mock, args.backend, 'free', 256,
                     lambda c, cli: exercise(c, cli, work, dest, args.study.resolve() if args.study else None))


if __name__ == '__main__':
    main()
