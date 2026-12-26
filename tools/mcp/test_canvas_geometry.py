"""Image size, canvas size, rotation and undo with text and shape layers; photos opened upright.

python tools/mcp/test_canvas_geometry.py <app folder> [--vulkan] [--keep folder]
What a layer describes (text position and size, shape frame) must follow the pixels: drawn again after an operation,
the layer stays where the operation put it. Runs in a private instance, without mouse or keyboard input.
"""
import argparse
from pathlib import Path
import sys
import tempfile
import time

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/'sdk/examples'))
import paint3d_batch  # noqa: E402


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('app', type=Path)
    parser.add_argument('--vulkan', action='store_true')
    parser.add_argument('--keep', type=Path)
    args = parser.parse_args()
    root = args.keep or Path(tempfile.mkdtemp(prefix='canvas-geometry-'))
    root.mkdir(parents=True, exist_ok=True)
    root = root.resolve()
    worker = paint3d_batch.Worker(args.app.resolve(), Path(tempfile.mkdtemp(prefix='canvas-profile-')), vulkan=args.vulkan)
    worker.deadline = time.monotonic()+240
    call = worker.invoke
    failures = []

    def check(what, ok, detail=''):
        print('ok  ' if ok else 'FAIL', what, detail, flush=True)
        if not ok:
            failures.append(what)

    def layer(identifier):
        return next(item for item in call('document.info')['layers'] if item['id'] == identifier)

    def render(name):
        out = call('shaderixel.render', file=name+'.png')
        target = root/(name+'.png')
        target.unlink(missing_ok=True)
        call('download', uri=out['reference']['uri'], file=target)
        return np.asarray(Image.open(target).convert('RGBA'), float)

    def box(image, channel):
        """Bounds of the pixels of one pure color (0 red, 2 blue)."""
        others = [c for c in range(3) if c != channel]
        ys, xs = np.nonzero((image[..., channel] > 150) & (image[..., others].max(2) < 100) & (image[..., 3] > 150))
        return (int(xs.min()), int(ys.min()), int(xs.max())+1, int(ys.max())+1) if len(xs) else None

    def near(a, b, tolerance):
        return a is not None and b is not None and all(abs(x-y) <= tolerance for x, y in zip(a, b))

    def scene():
        call('document.new', width=400, height=200, background='white')
        shape = call('layer.add', kind='shape', name='forme', shape=dict(type=0, rect=[40, 20, 140, 80], fill=[1, 0, 0, 1]))['id']
        text = call('layer.add', kind='text', name='texte', text=dict(content='Hg', size=60, color=[0, 0, 1, 1], x=220, y=90))['id']
        return shape, text

    def redraw(shape, text):
        """Asks for the layers to be drawn again from their description."""
        for identifier, key in ((shape, 'shape'), (text, 'text')):
            item = layer(identifier)
            if item['kind'] == key:
                call('layer.update', id=identifier, **{key: {'rect': item['shape']['rect']} if key == 'shape' else {'size': item['text']['size']+.001}})

    def operation(name, expected, tolerance, kinds, action, **params):
        shape, text = scene()
        start = render(name+'_0')
        before = (box(start, 0), box(start, 2))
        described = (layer(shape), layer(text))
        call('action.'+action, **params)
        done = render(name+'_1')
        after = (box(done, 0), box(done, 2))
        check(f'{name}: pixels', near(after[0], expected(before[0]), tolerance) and near(after[1], expected(before[1]), tolerance),
              f'{before} -> {after}')
        found = (layer(shape)['kind'], layer(text)['kind'])
        check(f'{name}: kinds', found == kinds, str(found))
        redraw(shape, text)
        again = render(name+'_2')
        check(f'{name}: drawn again at the same place', near(box(again, 0), after[0], 2) and near(box(again, 2), after[1], 2),
              f'{(box(again, 0), box(again, 2))}')
        # (one step for the operation, one for each layer drawn again)
        for _ in range(1+sum(kind != 'pixel' for kind in found)):
            call('shaderixel.undo')
        back = render(name+'_3')
        check(f'{name}: undo', back.shape == start.shape and np.abs(back-start).max() <= 2 and
              (layer(shape), layer(text)) == described, f'difference {np.abs(back-start).max() if back.shape == start.shape else back.shape}')

    try:
        while not worker.descriptor.is_file():
            time.sleep(.1)
        both = ('shape', 'text')
        operation('half', lambda b: [v/2 for v in b], 2, both, 'image_size', mode='percent', pct=50, interp=2)
        operation('double', lambda b: [v*2 for v in b], 3, both, 'image_size', mode='percent', pct=200, interp=2)
        operation('stretched', lambda b: [b[0]*2, b[1], b[2]*2, b[3]], 3, ('shape', 'pixel'), 'image_size', mode='pixels', w=800, h=200, interp=2)
        operation('larger', lambda b: [b[0]+50, b[1]+30, b[2]+50, b[3]+30], 1, both, 'canvas_size', w=100, h=60, relative=True, anchor=4)
        operation('cropped', lambda b: [b[0]-20, b[1]-10, b[2]-20, b[3]-10], 1, both, 'canvas_size', w=-40, h=-20, relative=True, anchor=4)
        operation('turned', lambda b: [200-b[3], b[0], 200-b[1], b[2]], 1, ('shape', 'pixel'), 'rotate', op=0)
        operation('mirrored', lambda b: [400-b[2], b[1], 400-b[0], b[3]], 1, ('shape', 'pixel'), 'rotate', op=3)

        # A photo held in each of the eight positions EXIF knows: always opened as it was seen.
        seen = np.zeros((40, 64, 3), np.uint8)
        seen[:20, :32], seen[:20, 32:], seen[20:, :32], seen[20:, 32:] = (255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 255)
        stored = {1: lambda a: a, 2: np.fliplr, 3: lambda a: np.rot90(a, 2), 4: np.flipud, 5: lambda a: a.transpose(1, 0, 2),
                  6: lambda a: np.rot90(a, 1), 7: lambda a: np.rot90(a, 2).transpose(1, 0, 2), 8: lambda a: np.rot90(a, -1)}
        for orientation, turn in stored.items():
            exif = Image.Exif()
            exif[0x0112] = orientation
            photo = root/f'photo{orientation}.jpg'
            Image.fromarray(np.ascontiguousarray(turn(seen))).save(photo, quality=95, subsampling=0, exif=exif)
            call('document.open', path=str(photo))
            shown = render(f'photo{orientation}')[..., :3]
            check(f'photo, orientation {orientation}', shown.shape == seen.shape and np.abs(shown-seen).mean() < 6,
                  f'{shown.shape[1]} x {shown.shape[0]}')
    finally:
        worker.close()
    print('FAILED: '+', '.join(failures) if failures else 'PASS')
    return 1 if failures else 0


if __name__ == '__main__':
    raise SystemExit(main())
