"""Text tool on the image: click, typing, selection, clipboard-free edits, undo, moving, nothing left by an empty click.

python tools/mcp/test_text_tool.py <app folder> [--vulkan] [--keep folder]
The input goes through ui.input (inside the application): the mouse and the keyboard of the computer are not used.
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
    root = args.keep or Path(tempfile.mkdtemp(prefix='text-tool-'))
    root.mkdir(parents=True, exist_ok=True)
    worker = paint3d_batch.Worker(args.app.resolve(), Path(tempfile.mkdtemp(prefix='text-profile-')), vulkan=args.vulkan)
    worker.deadline = time.monotonic()+100
    call = worker.invoke

    def act(*actions):
        while True:
            try:
                return call('ui.input', actions=list(actions))
            except RuntimeError as error:  # refused before any input (the menus are being indexed)
                if '"Busy"' not in str(error) or time.monotonic() > worker.deadline:
                    raise
                time.sleep(.2)

    def key(name, **mods):
        return dict(action='key', key=name, **mods)

    def click(x, y, **more):
        return dict(action='click', x=x, y=y, **more)

    def write(text):
        return dict(action='text', text=text)

    def layers():
        return call('document.info')['layers']

    def texts():
        return [layer for layer in layers() if layer.get('text')]

    def shot(name):
        shown = call('ui.capture')
        (root/name).unlink(missing_ok=True)
        worker.invoke('download', uri=shown['reference']['uri'], file=root/name)
        return np.asarray(Image.open(root/name).convert('RGB'), float)

    def ink(image, box):
        x0, y0, x1, y1 = box
        ys, xs = np.nonzero(image[y0:y1, x0:x1].max(2) < 60)
        assert len(xs), 'no text on the image'
        return int(xs.min())+x0, int(ys.min())+y0, int(xs.max())+x0+1, int(ys.max())+y0+1

    try:
        while not worker.descriptor.is_file():
            time.sleep(.1)
        call('document.new', width=1200, height=600, name='Texte')
        time.sleep(1)
        empty = shot('empty.png')
        ys, xs = np.nonzero(empty[72:600, 72:920].min(2) > 250)
        x0, y0, x1, y1 = xs.min()+72, ys.min()+72, xs.max()+73, ys.max()+73  # the white page in the window
        assert x1-x0 > 300, (x0, y0, x1, y1)
        page = (int(x0)+4, int(y0)+4, int(x1)-4, int(y1)-4)
        zoom = (x1-x0)/1200
        at = (int(x0+200*zoom), int(y0+150*zoom))
        aside = (int(x0+1000*zoom), int(y0+520*zoom))
        before = len(layers())

        # A click without any text leaves nothing, neither layer nor step.
        assert call('tool.select', id='text')['active'] == 'text'
        act(click(*at))
        assert len(layers()) == before+1
        act(key('escape'))
        assert len(layers()) == before
        print('PASS empty click leaves nothing')

        # Written on the image, accents and lines included; B, V, space... are letters, not tools.
        act(click(*at), write('Bvé là'), key('enter'), write('Œuvre'))
        assert [t['text']['content'] for t in texts()] == ['Bvé là\nŒuvre'], texts()
        assert call('tool.list')['active'] == 'text'
        assert texts()[0]['name'] == 'Bvé là'
        written = shot('written.png')
        ink(written, page)
        print('PASS typed on the image')

        # Caret and selection from the keyboard.
        act(key('home'), key('delete'), write('Oe'), key('up'), key('home'), key('right', shift=True), write('b'))
        assert texts()[0]['text']['content'] == 'bvé là\nOeuvre', texts()
        act(key('end', ctrl=True), key('left', ctrl=True, shift=True), key('backspace'), write('fin'))
        assert texts()[0]['text']['content'] == 'bvé là\nfin', texts()
        act(key('a', ctrl=True), write('Titre rouge'))
        assert texts()[0]['text']['content'] == 'Titre rouge', texts()
        print('PASS keyboard edits')

        # Undo and redo while writing, then after.
        act(key('z', ctrl=True))
        assert texts()[0]['text']['content'] != 'Titre rouge', texts()
        act(key('y', ctrl=True))
        assert texts()[0]['text']['content'] == 'Titre rouge', texts()
        act(key('enter', ctrl=True), click(*aside, button='middle'))
        assert len(texts()) == 1
        print('PASS undo and redo')

        # A click on the text comes back to it: the caret goes under the cursor, a double click takes the word.
        act(key('v'), key('t'))
        time.sleep(.3)
        box = ink(shot('title.png'), page)
        middle = (box[1]+box[3])//2
        act(click(box[0]+1, middle), write('X'))
        assert texts()[0]['text']['content'] == 'XTitre rouge', texts()
        act(key('backspace'), key('escape'))
        time.sleep(.6)
        act(click(box[2]-6, middle), click(box[2]-6, middle))
        act(write('bleu'))
        assert texts()[0]['text']['content'] == 'Titre bleu', texts()
        selected = [dict(action='drag', x=box[0]+1, y=middle, toX=box[2]+20, toY=middle), write('Drag')]
        time.sleep(.6)
        act(*selected)
        assert texts()[0]['text']['content'] == 'Drag', texts()
        assert len(texts()) == 1
        print('PASS click, double click and drag in the text')

        # A click beside ends the text without a new one; the next one starts another.
        time.sleep(.6)
        act(click(*aside))
        assert len(texts()) == 1
        time.sleep(.6)
        act(click(*aside), write('Deux'))
        assert sorted(t['text']['content'] for t in texts()) == ['Deux', 'Drag'], texts()
        act(key('escape'))
        call('shaderixel.undo')
        assert [t['text']['content'] for t in texts()] == ['Drag'], texts()
        print('PASS second text, one undo step')

        # Another operation in the middle of the typing: undone in the right order.
        time.sleep(.6)
        act(click(box[0]+3, middle), key('end'), write('!'))
        layer = texts()[0]
        assert layer['text']['content'] == 'Drag!', layer
        call('layer.update', id=layer['id'], opacity=.5)
        call('shaderixel.undo')
        assert texts()[0]['text']['content'] == 'Drag!' and abs(texts()[0]['opacity']-1) < 1e-3, texts()
        call('shaderixel.undo')
        assert texts()[0]['text']['content'] == 'Drag', texts()
        print('PASS steps stay in order')

        # Choosing another tool ends the text; its shortcuts are back.
        call('tool.select', id='move')
        act(key('b'))
        assert call('tool.list')['active'] == 'brush'
        assert texts()[0]['text']['content'] == 'Drag', texts()

        # A click at each end of the ink finds its own side.
        call('layer.delete', id=texts()[0]['id'])
        call('layer.add', kind='text', text=dict(content='AAAA BBBB', size=90, x=250, y=200, color=[0, 0, 0, 1]))
        call('tool.select', id='text')
        time.sleep(.6)
        box = ink(shot('second.png'), page)
        act(click(box[0]+2, (box[1]+box[3])//2), write('1'))
        time.sleep(.6)
        box = ink(shot('second.png'), page)
        act(click(box[2]-2, (box[1]+box[3])//2), write('2'))
        assert texts()[0]['text']['content'] == '1AAAA BBBB2', texts()
        shot('caret.png')
        print('PASS both ends')

        # The Move tool opens the text under a double click, everything selected.
        act(key('escape'))
        call('tool.select', id='move')
        time.sleep(.6)
        centre = ((box[0]+box[2])//2, (box[1]+box[3])//2)
        act(click(*centre), click(*centre))
        act(write('Neuf'))
        assert call('tool.list')['active'] == 'text' and texts()[0]['text']['content'] == 'Neuf', texts()
        print('PASS double click with the Move tool')

        # Ctrl moves the text without leaving the tool, in one step.
        time.sleep(.6)
        box = ink(shot('second.png'), page)
        start, held = texts()[0]['text'], dict(ctrl=True)
        middle = (box[1]+box[3])//2
        act(dict(action='drag', x=box[0]+8, y=middle, toX=box[0]+8+int(60*zoom), toY=middle+int(30*zoom), **held))
        moved = texts()[0]['text']
        assert moved['content'] == 'Neuf' and 40 < moved['x']-start['x'] < 80 and 15 < moved['y']-start['y'] < 45, (start, moved)
        call('shaderixel.undo')
        assert abs(texts()[0]['text']['x']-start['x']) < .01, texts()
        print('PASS moved with Ctrl')

        # Turned by a quarter: the text reads downwards, so do the caret and the clicks.
        call('layer.delete', id=texts()[0]['id'])
        call('layer.add', kind='text', text=dict(content='AAAA BBBB', size=60, x=440, y=260, color=[0, 0, 0, 1]))
        call('shaderixel.filter_add', layer=texts()[0]['id'], effect='transform_2d', params=dict(rotation=90))
        call('tool.select', id='text')
        time.sleep(.6)
        box = ink(shot('turned.png'), page)
        assert box[3]-box[1] > 2*(box[2]-box[0]), box
        across = (box[0]+box[2])//2
        act(click(across, box[1]+2), write('1'))
        time.sleep(.6)
        box = ink(shot('turned.png'), page)
        act(click(across, box[3]-2), write('2'))
        assert texts()[0]['text']['content'] == '1AAAA BBBB2', texts()
        # Moved where the cursor goes, not along its own turned axes.
        time.sleep(.6)
        box = ink(shot('turned.png'), page)
        act(dict(action='drag', x=across, y=box[1]+8, toX=across+90, toY=box[1]+8, steps=12, **held))
        time.sleep(.3)
        after = ink(shot('turned.png'), page)
        assert abs(after[0]-box[0]-90) < 12 and abs(after[1]-box[1]) < 12, (box, after)
        print('PASS turned text')
    finally:
        worker.close()


if __name__ == '__main__':
    main()
