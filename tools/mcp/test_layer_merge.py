"""Merge down and merge visible: the image looks the same after as before, with opacities, clipping masks and undo.

python tools/mcp/test_layer_merge.py <app folder> [--vulkan] [--keep folder]
Runs in a private instance, without mouse or keyboard input.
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

RED, GREEN, BLUE = [1, 0, 0, 1], [0, .8, 0, 1], [0, 0, 1, 1]
# name, layers from bottom to top above a white background (rectangle, color, opacity, clipped), command
CASES = [
    ('opaque', [([20, 20, 140, 100], RED, 1, False), ([80, 60, 180, 140], BLUE, .6, False)], 'merge_down'),
    ('faded base', [([20, 20, 140, 100], RED, .5, False), ([80, 60, 180, 140], BLUE, .8, False)], 'merge_down'),
    ('clipped on a faded base', [([20, 20, 140, 100], RED, .5, False), ([80, 60, 180, 140], BLUE, .8, True)], 'merge_down'),
    ('second clipped layer', [([20, 20, 140, 100], RED, 1, False), ([60, 40, 120, 90], GREEN, .7, True),
                              ([80, 60, 180, 140], BLUE, .5, True)], 'merge_down'),
    ('visible, with clipping', [([20, 20, 140, 100], RED, .7, False), ([60, 40, 170, 90], GREEN, .7, True),
                                ([10, 10, 60, 50], BLUE, .5, False)], 'merge_visible'),
    ('flatten', [([20, 20, 140, 100], RED, .7, False), ([60, 40, 170, 90], GREEN, .7, True)], 'flatten'),
]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('app', type=Path)
    parser.add_argument('--vulkan', action='store_true')
    parser.add_argument('--keep', type=Path)
    args = parser.parse_args()
    root = args.keep or Path(tempfile.mkdtemp(prefix='layer-merge-'))
    root.mkdir(parents=True, exist_ok=True)
    root = root.resolve()
    worker = paint3d_batch.Worker(args.app.resolve(), Path(tempfile.mkdtemp(prefix='merge-profile-')), vulkan=args.vulkan)
    worker.deadline = time.monotonic()+240
    call = worker.invoke
    failures = []

    def render(name):
        out = call('shaderixel.render', file=name+'.png')
        target = root/(name+'.png')
        target.unlink(missing_ok=True)
        call('download', uri=out['reference']['uri'], file=target)
        return np.asarray(Image.open(target).convert('RGBA'), float)

    try:
        while not worker.descriptor.is_file():
            time.sleep(.1)
        for number, (name, layers, command) in enumerate(CASES):
            call('document.new', width=200, height=160, background='white')
            for rect, color, opacity, clipped in layers:
                identifier = call('layer.add', kind='shape', opacity=opacity, shape=dict(type=0, rect=rect, fill=color))['id']
                if clipped:
                    call('layer.update', id=identifier, clipped=True)
            count = len(call('document.info')['layers'])
            before = render(f'{number}_before')
            call('action.'+command)
            merged = len(call('document.info')['layers'])
            after = render(f'{number}_after')
            call('shaderixel.undo')
            back = render(f'{number}_undo')
            change, undone = np.abs(after-before).max(), np.abs(back-before).max()
            expected = count-1 if command == 'merge_down' else merged  # (visible, flatten: the pixels are what counts)
            ok = change <= 3 and undone <= 1 and merged == expected and merged < count and len(call('document.info')['layers']) == count
            print('ok  ' if ok else 'FAIL', name, f'difference {change:.0f}, after undo {undone:.0f}, layers {count} -> {merged}', flush=True)
            if not ok:
                failures.append(name)
    finally:
        worker.close()
    print('FAILED: '+', '.join(failures) if failures else 'PASS')
    return 1 if failures else 0


if __name__ == '__main__':
    raise SystemExit(main())
