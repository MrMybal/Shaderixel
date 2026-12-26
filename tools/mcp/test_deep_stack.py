"""A layer at the bottom of a tall stack stays visible, whatever the number of layers above it.

python tools/mcp/test_deep_stack.py <app folder> [--size 64] [--counts 200,300,600] [--backend d3d12|vulkan]
Each layer adds a level to the generated graph: past 256 of them the bottom ones used to vanish. A size above 6000
goes through the evaluation by tiles.
"""
import argparse
from pathlib import Path
import sys
import tempfile
import time

import numpy as np
from PIL import Image

from test_graph_access import run_instance
from test_shaderixel_mcp import make_png, provider


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('build', type=Path)
    parser.add_argument('--size', type=int, default=64)
    parser.add_argument('--counts', default='200,300,600')
    parser.add_argument('--backend', default='d3d12')
    args = parser.parse_args()
    Image.MAX_IMAGE_PIXELS = None
    build, lost = args.build.resolve(), []

    with tempfile.TemporaryDirectory(prefix='deep-', dir=build, ignore_cleanup_errors=True) as temp, provider() as mock:
        work = Path(temp)
        make_png(work/'start.png', 64)

        def test(client, cli):
            client.timeout = 120

            def call(op, **parameters):
                answer = client.tool(op, **parameters)
                assert not answer.get('isError'), (op, str(answer)[:600])
                return answer['structuredContent']

            call('document.new', width=args.size, height=args.size, background='transparent')
            total = len(call('document.info')['layers'])+1
            call('layer.add', kind='shape', name='bottom', shape=dict(type=0, rect=[0, 0, args.size, args.size], fill=[1, 0, 0, 1]))
            for count in (int(value) for value in args.counts.split(',')):
                while total < count:
                    call('layer.add', kind='fill', effect='cy_draw_solid_color', opacity=0, name=f'empty {total}')
                    total += 1
                start = time.monotonic()
                out = call('shaderixel.render', file=f'deep{count}.png')
                taken = time.monotonic()-start
                path = work/f'deep{count}.png'
                cli.download(out['reference']['uri'], path)
                pixel = np.asarray(Image.open(path).convert('RGBA'))[args.size//2, args.size//2].tolist()
                visible = pixel[0] > 200 and pixel[3] > 200
                if not visible:
                    lost.append(count)
                print(f'{args.size} px, {count} layers: {"ok" if visible else "BOTTOM LAYER LOST"} {pixel}, rendered in {taken:.2f} s', flush=True)

        run_instance(build, work, work/'start.png', mock, args.backend, 'free', 64, test)
    print('FAILED '+str(lost) if lost else 'PASS')
    return 1 if lost else 0


if __name__ == '__main__':
    raise SystemExit(main())
