"""An 8192 x 4096 skin: opened, projected on, painted and exported at its own size, through a real instance."""
import argparse
import math
from pathlib import Path
import tempfile
import time

import numpy as np
from PIL import Image

from test_graph_access import run_instance
from test_shaderixel_mcp import make_png, provider

Image.MAX_IMAGE_PIXELS = None


def cylinder(path, rows=8, columns=48):
    lines = []
    for j in range(rows + 1):
        for i in range(columns + 1):
            a = 2 * math.pi * i / columns
            lines += [f'v {math.sin(a):.6f} {2 - 4 * j / rows:.6f} {math.cos(a):.6f}', f'vt {i / columns:.6f} {1 - j / rows:.6f}']
    for j in range(rows):
        for i in range(columns):
            p = j * (columns + 1) + i + 1
            a, b, c, d = p, p + columns + 1, p + columns + 2, p + 1
            lines += [f'f {a}/{a} {b}/{b} {c}/{c}', f'f {a}/{a} {c}/{c} {d}/{d}']
    path.write_text('\n'.join(lines) + '\n', encoding='utf-8')


def read(path):
    with Image.open(path) as picture:
        return np.array(picture.convert('RGB')).astype(int)


def exercise(client, work, source):
    # A full 8192 x 4096 export can exceed the normal interactive request timeout.
    client.timeout = 180

    def call(op, **params):
        start = time.monotonic()
        reply = client.tool(op, **params)
        assert not reply.get('isError'), (op, str(reply)[:600])
        print(f'{op} {time.monotonic() - start:.1f} s', flush=True)
        return reply['structuredContent']

    def refuse(op, **params):
        reply = client.tool(op, **params)
        assert reply.get('isError'), (op, str(reply)[:600])

    def export(name):
        call('paint3d.export', folder=str(work / name), name='Skin', size='native', format='png8', atlas=True)
        color = next(f for f in sorted((work / name).glob('*.png')) if 'base' in f.name.lower())
        return read(color)

    mesh = work / 'body.obj'
    cylinder(mesh)
    refuse('paint3d.new', mesh='file', path=str(mesh), resolution=8192, aspect='2:1', autoUv=True)
    made = call('paint3d.new', mesh='file', path=str(mesh), resolution=8192, aspect='2:1', channels=['base_color'])
    assert (made['width'], made['height']) == (8192, 4096), made
    call('paint3d.import_maps', baseColor=str(source))
    original = read(source)
    opened = export('opened')
    assert opened.shape == original.shape == (4096, 8192, 3)
    # Beyond the ends of the island the texture has no surface.
    off = np.abs(opened - original).max(2)
    print('opened: worst difference', off.max(), 'levels,', f'{(off > 1).mean():.2e} of the texels over 1', flush=True)
    assert (off > 1).mean() < 1e-4

    # A 16 bit photo, projected from the front, then a stroke on it.
    photo = work / 'photo.png'
    ramp = np.tile(np.linspace(20000, 21000, 600).astype(np.uint16), (600, 1))
    Image.fromarray(ramp).save(photo)
    camera = dict(yaw=0, pitch=0, distance=3, fov=.7)
    placed = call('paint3d.project_reference', image=str(photo), minDot=.2, target=[0, 0, 0], **camera)
    projected = export('projected')
    changed = np.abs(projected - opened).max(2) > 2
    print('projected:', placed['visible'], 'texels,', f'{changed.mean():.1%} changed', flush=True)
    assert placed['visible'] > 1e6 and .02 < changed.mean() < .6
    call('paint3d.camera', target=[0, 0, 0], **camera)
    call('paint3d.brush', baseColor=[1, 0, 0], channels=['base_color'], hardness=1, flow=1, opacity=1)
    call('paint3d.stroke', points=[[.45, .5], [.55, .5]], viewWidth=1024, viewHeight=1024, diameter=40)
    painted = export('painted')
    stroke = np.abs(painted - projected).max(2) > 2
    ys, xs = np.nonzero(stroke)
    print('stroke:', stroke.sum(), 'texels,', xs.max() - xs.min() + 1, 'x', ys.max() - ys.min() + 1, flush=True)
    assert 1000 < stroke.sum() < stroke.size / 10 and not stroke[~changed].any()

    for name, size, asked in (('whole', (8192, 4096), {}), ('small', (1024, 512), {'size': 1024})):
        call('paint3d.analyze', folder=str(work / name), **asked)
        with Image.open(work / name / 'diagnostic.png') as picture:
            assert picture.size == size
    print('PASS 8192 x 4096 opened, projected, painted, exported and analyzed', flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('build', type=Path)
    parser.add_argument('--backend', choices=['d3d12', 'vulkan'], default='d3d12')
    parser.add_argument('--image', type=Path, help='A color map of 8192 x 4096 to use instead of a computed one')
    args = parser.parse_args()
    build = args.build.resolve()
    with tempfile.TemporaryDirectory(prefix='large-', dir=build) as temp, provider() as mock:
        work = Path(temp)
        start = work / 'start.png'
        make_png(start, 64)
        source = args.image
        if not source:
            source = work / 'skin.png'
            y, x = np.mgrid[0:4096, 0:8192]
            rgb = np.stack((170 + 40 * np.sin(x / 300), 120 + 30 * np.cos(y / 200), 90 + (x + y) % 2 * 20), 2)
            Image.fromarray(rgb.astype(np.uint8)).save(source, compress_level=1)
        run_instance(build, work, start, mock, args.backend, 'free', 64, lambda client, _: exercise(client, work, source.resolve()))


if __name__ == '__main__':
    main()
