"""Assistant workflow on private hidden workers: undo groups, targeted documents, map replacement, exports, recovery.

    python tools/mcp/test_ai_workflow.py <application folder> [--vulkan] [part ...]

Standard library only. Each part starts its own worker, so parts can run at the same time.
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import threading
import time
import zlib


def png(path, w, h, rgb, bits=8):
    """rgb: a color, or a function of x (0..1) for a horizontal gradient."""
    color = rgb if callable(rgb) else lambda x: rgb
    row = b''.join(struct.pack('>H', c * 257) if bits == 16 else bytes([c]) for x in range(w) for c in color(x / (w - 1)))
    chunk = lambda t, d: struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
    path.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, bits, 2, 0, 0, 0)) +
                     chunk(b'IDAT', zlib.compress((b'\0' + row) * h, 1)) + chunk(b'IEND', b''))
    return str(path)


def tga(path, w, h, rgb):
    path.write_bytes(struct.pack('<BBBHHBHHHHBB', 0, 0, 2, 0, 0, 0, 0, 0, w, h, 24, 0x20) + bytes(rgb[::-1]) * (w * h))
    return str(path)


def pixels(path):
    """8-bit PNG -> (width, height, channels, rows)."""
    data = Path(path).read_bytes()
    at, body = 8, b''
    while at < len(data):
        n, = struct.unpack('>I', data[at:at + 4])
        kind = data[at + 4:at + 8]
        if kind == b'IHDR':
            w, h, bits, color = struct.unpack('>IIBB', data[at + 8:at + 18])
        elif kind == b'IDAT':
            body += data[at + 8:at + 8 + n]
        at += 12 + n
    assert bits == 8
    c = {0: 1, 2: 3, 4: 2, 6: 4}[color]
    raw, prior, rows = zlib.decompress(body), bytearray(w * c), []
    for y in range(h):
        f = raw[y * (w * c + 1)]
        line = bytearray(raw[y * (w * c + 1) + 1:(y + 1) * (w * c + 1)])
        for i in range(w * c):
            a = line[i - c] if i >= c else 0
            b = prior[i]
            if f == 1: line[i] = (line[i] + a) & 255
            elif f == 2: line[i] = (line[i] + b) & 255
            elif f == 3: line[i] = (line[i] + (a + b) // 2) & 255
            elif f == 4:
                d = prior[i - c] if i >= c else 0
                p = a + b - d
                pa, pb, pd = abs(p - a), abs(p - b), abs(p - d)
                line[i] = (line[i] + (a if pa <= pb and pa <= pd else b if pb <= pd else d)) & 255
        rows.append(bytes(line))
        prior = line
    return w, h, c, rows


def texel(path, x, y):
    w, h, c, rows = pixels(path)
    x, y = int(x * (w - 1)), int(y * (h - 1))
    return tuple(rows[y][x * c:x * c + 3])


def near(a, b, tolerance=2):
    return all(abs(x - y) <= tolerance for x, y in zip(a, b))


class Worker:
    def __init__(self, app, exe, folder=None, **env):
        self.app = app
        self.root = folder or Path(tempfile.mkdtemp(prefix='sx_workflow_'))
        for name in ('state', 'config'):
            (self.root / name).mkdir(exist_ok=True)
        (self.root / 'batch-worker.json').write_text('{}')
        (self.root / 'config/shaderixel_settings.json').write_text(json.dumps(
            {'updates': {'checkAtStartup': False}, 'ai': {'mcpProfile': 'free'}}))
        self.env = dict(os.environ, SHADERIXEL_BATCH_PROFILE=str(self.root), SHADERIXEL_LINK_DISABLE='1',
                        SHADERIXEL_MCP_STATE_DIR=str(self.root / 'state'), **env)
        self.log = (self.root / 'out.log').open('ab')
        self.process = subprocess.Popen([str(app / exe), '--mcp'], cwd=self.root, env=self.env, stdout=self.log, stderr=self.log)

    def ready(self):
        end = time.monotonic() + 90
        while time.monotonic() < end:
            assert self.process.poll() is None, f'worker exited with {self.process.returncode}'
            if (self.root / f'state/instance-{self.process.pid}.json').is_file():
                code, text = self.raw('api.status')
                if code == 0:
                    assert json.loads(text)['batchWorker']
                    return self
            time.sleep(.3)
        raise AssertionError('worker not ready')

    def raw(self, op, **args):
        r = subprocess.run([str(self.app / 'ShaderixelCli.exe'), '--instance', str(self.process.pid), 'invoke', op, '-'], env=self.env,
                           input=json.dumps(args), capture_output=True, text=True, encoding='utf-8', timeout=180)
        return r.returncode, r.stdout or r.stderr

    def __call__(self, op, **args):
        code, text = self.raw(op, **args)
        assert code == 0, (op, text[:600])
        return json.loads(text)

    def refused(self, op, **args):
        code, text = self.raw(op, **args)
        assert code, (op, 'accepted', text[:300])
        return text

    def stop(self, kill=False):
        if self.process.poll() is None:
            self.process.kill() if kill else self.process.terminate()
        self.process.wait(timeout=30)
        self.log.close()


def groups(call, root):
    def layers():
        return len(call('document.info')['layers'])

    def add():
        for i in range(3):
            call('layer.add', kind='fill', effect='solid_color', name=f'L{i}')
    call('document.new', width=64, height=64)
    start = layers()
    call('history.group', action='begin')
    add()
    call('history.group', action='end')
    call('shaderixel.undo')
    assert layers() == start, 'one undo takes the whole group back'
    call.raw('history.group', action='end')  # nothing open
    call('history.group', action='begin')
    add()
    call('history.group', action='end')
    call('shaderixel.undo')
    assert layers() == start, 'a stray end must not break the next group'
    add()
    call('shaderixel.undo')
    assert layers() == start + 2, 'without a group each operation is a step'


def documents(call, root):
    first = call('document.new', width=64, height=64, name='A')['document']
    second = call('document.new', width=64, height=64, name='B')['document']
    count = lambda i: len(call('document.info', document=i)['layers'])
    a, b = count(first), count(second)
    call('layer.add', kind='fill', effect='solid_color', name='in A', document=first)
    assert (count(first), count(second)) == (a + 1, b), 'the operation must reach the document asked for'
    assert call('document.info')['document'] == second, 'the shown tab stays'
    call.refused('document.info', document=999999)


def maps(call, root):
    exported = 0

    def export(role):
        nonlocal exported
        exported += 1
        folder = root / f'export{exported}'
        call('paint3d.export_unreal', folder=str(folder), materialOnly=True)
        return next(folder.glob(f'*_{role}.png'))
    size = 1024
    call('paint3d.new', mesh='plane', name='imp', resolution=size)
    ids = lambda: [layer['id'] for layer in call('document.info')['layers']]
    call('paint3d.import_maps', baseColor=png(root / 'a.png', size, size, (128, 64, 32)),
         orm=png(root / 'orm.png', size, size, (255, 100, 0)), masks=png(root / 'masks.png', size, size, (255, 0, 0)))
    before = ids()
    again = png(root / 'b.png', size, size, (200, 90, 40))
    assert 'replace' in call.refused('paint3d.import_maps', baseColor=again)
    call('paint3d.import_maps', baseColor=again, replace=True)
    assert ids() == before, 'a replacement keeps the layers'
    assert near(texel(export('BaseColor'), .5, .5), (200, 90, 40))
    call('shaderixel.undo')
    assert near(texel(export('BaseColor'), .5, .5), (128, 64, 32)), 'one undo brings the previous map back'
    # Another size, 16 bits, another format.
    reply = call('paint3d.import_maps', baseColor=png(root / 'c.png', 512, 512, (10, 200, 90), 16), replace=True)
    assert '512' in reply['notes']['baseColor'] and '16 bits' in reply['notes']['baseColor'], reply
    assert near(texel(export('BaseColor'), .5, .5), (10, 200, 90))
    reply = call('paint3d.import_maps', baseColor=tga(root / 'd.tga', 128, 128, (90, 20, 210)), replace=True)
    assert near(texel(export('BaseColor'), .5, .5), (90, 20, 210))
    # A correction follows the new map.
    mask = call('paint3d.mask', action='add', name='Wear', channel='r')['masks'][-1]['id']
    call('paint3d.mask', action='update', id=mask, delta=.2)
    assert near(texel(export('ORM'), .5, .5), (255, 151, 0))
    reply = call('paint3d.import_maps', orm=png(root / 'orm2.png', size, size, (255, 30, 255)), replace=True)
    assert 'warning' not in reply, reply
    assert near(texel(export('ORM'), .5, .5), (255, 81, 255)), 'the correction applies to the replaced map'
    call('shaderixel.undo')
    assert near(texel(export('ORM'), .5, .5), (255, 151, 0)), 'one undo for the replacement and its corrections'
    (root / 'broken.png').write_bytes(b'not an image')
    before = call('paint3d.info')['sources']
    call.refused('paint3d.import_maps', baseColor=str(root / 'broken.png'), replace=True)
    assert call('paint3d.info')['sources'] == before, 'a failed import links nothing'


def fresh_masks(call, root):
    """An export asked while the mesh maps of a smart material are baked waits for its masks."""
    call('paint3d.new', mesh='cube', name='smart', resolution=1024)
    names = [m['name'] for m in call('paint3d.smart_material', action='list')['library'] if m.get('family') not in ('morphology', 'character')]
    call('paint3d.smart_material', action='apply', name=names[0])
    call('paint3d.bake', action='start', kind='smart_masks', size=1024)
    running = call('paint3d.bake', action='status', kind='smart_masks')['running']
    call('paint3d.export_unreal', folder=str(root / 'now'), materialOnly=True)
    end = time.monotonic() + 60
    while call('paint3d.bake', action='status', kind='smart_masks')['running']:
        assert time.monotonic() < end
        time.sleep(.2)
    call('paint3d.export_unreal', folder=str(root / 'later'), materialOnly=True)
    print(f'  {names[0]}, baking when the export was asked: {running}', flush=True)
    varied = False
    for role in ('BaseColor', 'ORM'):
        a, b = (next((root / name).glob(f'*_{role}.png')) for name in ('now', 'later'))
        (*_, c, first), (*_, final) = pixels(a), pixels(b)
        assert first == final, f'{role} exported before its masks were ready'
        varied |= len({row[i:i + 3] for row in final[::16] for i in range(0, 1024 * c, 16 * c)}) > 64
    assert varied, 'the masks show in the maps'


def strokes(call, root):
    """Undo keeps only the tiles a stroke touched: every pixel must still come back, and return with redo."""
    def shot(name):
        path = root / f'{name}.sxl'
        call('document.save', path=str(path))
        reply = call('shaderixel.render')
        out = root / f'{name}.png'
        subprocess.run([str(call.app / 'ShaderixelCli.exe'), '--instance', str(call.process.pid), 'download',
                        reply['reference']['uri'], str(out)], env=call.env, check=True, capture_output=True, timeout=60)
        return pixels(out)[3]
    call('document.new', width=700, height=500, background='transparent')
    call('layer.add', kind='pixel', name='Paint')
    line = [[20, 30], [650, 470, .3], [680, 20]]
    images = [shot('start')]
    for i, options in enumerate((dict(size=90, hardness=0), dict(size=40, opacity=.02, hardness=.1), dict(size=70, erase=True, hardness=0),
                                 dict(size=3, points=[[-20, 250], [720, 251]]), dict(size=600, hardness=0, opacity=.3, points=[[699, 499]]))):
        call('paint.stroke', **{'points': line, 'color': [1, .3, .1, 1], **options})
        images.append(shot(f'step{i}'))
        assert images[-1] != images[-2], f'stroke {i} painted nothing'
    for i in range(len(images) - 2, -1, -1):
        call('shaderixel.undo')
        assert shot(f'undo{i}') == images[i], f'undo of stroke {i} left pixels behind'
    for i in range(1, len(images)):
        call('shaderixel.redo')
        assert shot(f'redo{i}') == images[i], f'redo of stroke {i} differs'


def busy(call, root):
    call('document.new', width=4096, height=4096)
    call('layer.add', kind='fill', effect='solid_color', name='c')
    result = {}
    thread = threading.Thread(target=lambda: result.update(r=call.raw('shaderixel.render')))
    thread.start()
    worst = 0
    while thread.is_alive():
        t = time.monotonic()
        call('api.status')
        worst = max(worst, time.monotonic() - t)
    assert result['r'][0] == 0, result
    print(f'  status answered within {worst * 1000:.0f} ms while a 4096 px PNG was written', flush=True)
    assert worst < .7, 'the interface waits for the PNG'


def device_lost(app, exe):
    call = Worker(app, exe, SX_TEST_DEVICE_LOST='5')
    try:
        code = call.process.wait(timeout=60)
    finally:
        call.stop(kill=True)
    assert code == 3, f'exit code {code}'
    shutil.rmtree(call.root)


def recovery(app, exe):
    call = Worker(app, exe, SX_TEST_AUTOSAVE='1')
    root = call.root
    try:
        call.ready()
        call('document.new', width=64, height=64, name='Precious')
        call('layer.add', kind='fill', effect='solid_color', name='Kept')
        end = time.monotonic() + 30
        while not list(root.glob('**/recovery/*/*.sxl')):
            assert time.monotonic() < end, 'no automatic copy'
            time.sleep(.2)
        time.sleep(1)
        layers = [l['name'] for l in call('document.info')['layers']]
        row = call('document.list')['documents'][0]
        assert row['dirty'] and row['name'] == 'Precious', 'an automatic copy is not a save: ' + str(row)
    finally:
        call.stop(kill=True)
    call = Worker(app, exe, root, SX_TEST_AUTOSAVE='1')
    try:
        call.ready()
        # MCP can answer before the eighth startup frame, when recovery runs.
        end = time.monotonic() + 30
        while not call('document.list')['documents']:
            assert time.monotonic() < end, 'the recovery copy was not reopened'
            time.sleep(.2)
        info = call('document.info')
        assert info['name'] == 'Precious' and [l['name'] for l in info['layers']] == layers, info
        call('document.save', path=str(root / 'saved.sxl'))
        end = time.monotonic() + 15
        while list(root.glob('**/recovery/*/*.sxl')):
            assert time.monotonic() < end, 'the copy stays after a real save'
            time.sleep(.2)
    finally:
        call.stop()
    shutil.rmtree(root)


PARTS = dict(groups=groups, documents=documents, maps=maps, fresh_masks=fresh_masks, strokes=strokes, busy=busy)
ALONE = dict(device_lost=device_lost, recovery=recovery)

if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('app', type=Path)
    parser.add_argument('--vulkan', action='store_true')
    parser.add_argument('parts', nargs='*')
    options = parser.parse_intermixed_args()
    application = options.app.resolve()
    program = 'ShaderixelVk.exe' if options.vulkan else 'Shaderixel.exe'
    for part in options.parts or [*PARTS, *ALONE]:
        began = time.monotonic()
        if part in ALONE:
            ALONE[part](application, program)
        else:
            worker = Worker(application, program)
            try:
                PARTS[part](worker.ready(), worker.root)
            finally:
                worker.stop()
            shutil.rmtree(worker.root, ignore_errors=True)
        print(f'PASS {part} ({time.monotonic() - began:.0f} s)', flush=True)
