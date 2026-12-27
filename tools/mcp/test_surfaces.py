"""Procedural surfaces measured on their files: values, slopes in millimetres, covered area, project and one-call results.

    python tools/mcp/test_surfaces.py [folder of Shaderixel.exe] [--vulkan]

Runs in a private hidden Shaderixel (Windows). The open editor is not touched.
"""
import json
import math
from pathlib import Path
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


def refused(code, call, **args):
    try:
        call(**args)
    except ShaderixelError as error:
        return error.code == code or f'{error.code}: {error.message}'
    return 'accepted'


def gray(path):
    image = Image.open(path)
    data = np.asarray(image)
    return image.mode, data.astype(np.float64)/(65535 if data.dtype != np.uint8 else 255)


# A ramp from 0 to 1 over the width: its five known values must be found again in every channel.
RAMP = {'id': 'ramp', 'code': 'float4 Effect(EffectContext c) { return float4(c.uv.xxx, 1); }'}


def run(sx, out):
    out = Path(out)
    generate = sx.surface.generate

    # Values through every channel of the one-call export.
    channels = ['roughness', 'metallic', 'ao', 'height', 'opacity']
    r = generate(nodes=[RAMP], outputs={'baseColor': '#808080', **{c: {'node': 'ramp', 'component': 'r'} for c in channels}}, depthMm=1, size=100,
                 width=256, folder=str(out/'ramp'), name='Ramp', presetName='separate', format='png16', maps=['Roughness', 'Metallic', 'AO', 'Height', 'Opacity'])
    for file in r['files']:
        mode, data = gray(file)
        line = data[128]
        want = [(x + .5)/256 for x in (0, 64, 128, 192, 255)]
        error = max(abs(line[x] - w) for x, w in zip((0, 64, 128, 192, 255), want))
        check(mode.startswith('I') and error < 2e-3, f'{Path(file).stem}: 16-bit gray, largest error {error:.5f} on five values')
    check(abs(r['stats']['roughness']['mean'] - .5) < 1e-3, 'mean of the ramp in stats')

    # A constant stays constant over a varied relief, for any recipe.
    r = generate(recipe='facade_brick', outputs={'roughness': .5}, width=512, folder=str(out/'constant'), name='C')
    s = r['stats']['roughness']
    check(abs(s['min'] - .5) < 3e-3 and abs(s['max'] - .5) < 3e-3, f"constant roughness .5 on bricks: {s['min']:.4f} to {s['max']:.4f}")

    # Slope: a triangle of 100 mm over 100 cm, on textures of any size and proportions, gives 100 / 500.
    tent = {'id': 'tent', 'code': 'float4 Effect(EffectContext c) { float h = 1 - abs(c.uv.x * 2 - 1); return float4(h.xxx, 1); }'}
    for size, w, h in ((100, 512, 512), ({'widthCm': 100, 'heightCm': 50}, 1024, 512), ({'widthCm': 100, 'heightCm': 100}, 1024, 256)):
        r = generate(nodes=[tent], height='tent', depthMm=100, size=size, width=w, heightPx=h, folder=str(out/f'slope{w}x{h}'), name='S', format='png16', maps=['Normal'])
        image = np.asarray(Image.open(r['files'][0]), np.float64)
        n = (image[h//2, w//4, :3]/(65535 if image.max() > 255 else 255))*2 - 1
        slope = abs(n[0]/n[2])
        check(abs(slope - .2) < .006, f'slope of 100 mm over 50 cm at {w}x{h}: {slope:.4f} for 0.2000')
    check(abs(r['pomScale'] - .1) < 1e-6, 'pomScale = depth / width')

    # Coverage: the threshold is the covered area, whatever the noise.
    for noise in (dict(sizeCm=40, octaves=3), dict(sizeCm=8, octaves=7, contrast=4)):
        for cover in (.2, .65):
            r = generate(nodes=[{'id': 'n', 'effect': 'sx_noise', 'params': noise}, {'id': 'e', 'effect': 'sx_equalize', 'inputs': ['n'], 'params': {'component': 0}},
                                {'id': 't', 'effect': 'sx_threshold', 'inputs': ['e'], 'params': {'coverage': cover, 'softness': 0}}],
                         height='n', depthMm=2, size=200, width=512, folder=str(out/'cover'), name='K', maps=['Height'], overwrite=True,
                         masks=[{'name': 'cover', 'node': 't'}])
            mean = r['masks'][0]['mean']
            check(abs(mean - cover) < .01, f'covered area {cover}: {mean:.4f}')

    # Every pattern repeats without a seam: the step across the border is that of its neighbours.
    for effect in ('masonry', 'shingles', 'planks', 'cells', 'noise', 'streaks'):
        r = generate(nodes=[{'id': 'p', 'effect': 'sx_' + effect}], height='p', depthMm=10, size={'widthCm': 137, 'heightCm': 91}, width=512, heightPx=512,
                     folder=str(out/'tile'), name=effect, maps=['Height'])
        h = gray(r['files'][0])[1]
        worst = 0
        for a in (h, h.T):
            steps = np.abs(np.diff(a, axis=1)).mean(0)
            worst = max(worst, np.abs(a[:, 0] - a[:, -1]).mean()/max(np.quantile(steps, .98), 1e-4))
        check(worst < 1.6 and h.max() - h.min() > .1, f'sx_{effect} repeats at 137 x 91 cm (border step x{worst:.2f})')

    # The recipe written beside the maps gives the same pixels again.
    a = generate(recipe='facade_peeling_render', set={'coat': {'coverage': .4}}, width=512, folder=str(out/'again'), name='A')
    b = generate(recipe=a['recipeFile'], width=512, folder=str(out/'again'), name='B')
    same = all(np.array_equal(np.asarray(Image.open(x)), np.asarray(Image.open(y))) for x, y in zip(a['files'], b['files']))
    check(same and len(a['files']) == 4, f"recipe file gives identical maps ({len(a['files'])} files)")

    # Refusals, before anything is written.
    check(refused('ConfirmationRequired', generate, recipe='facade_brick', width=256, folder=str(out/'again'), name='A') is True, 'an existing file is kept')
    check(refused('InvalidParameters', generate, recipe='nothing', folder=str(out/'no')) is True, 'unknown recipe')
    check(refused('InvalidParameters', generate, recipe='facade_brick', set={'bricks': {'nope': 1}}, folder=str(out/'no')) is True, 'unknown parameter')
    check(refused('InvalidParameters', generate, nodes=[RAMP], height='ramp', folder=str(out/'no')) is True, 'depth required')
    check(not (out/'no').exists(), 'a refusal writes nothing')

    # In a project: same recipe, same values.
    recipe = sx.surface.recipes(id='facade_brick')
    sx.paint3d.new(mesh='plane', resolution=1024, name='Wall', channels=['baseColor', 'roughness', 'metallic', 'normal', 'ao', 'height'])
    made = sx.paint3d.procedural(nodes=recipe['graph']['nodes'], outputs=recipe['graph']['outputs'], depthMm=recipe['graph']['depthMm'], size=recipe['size'])
    project = {c: sx.paint3d.export_map(channel=c) for c in ('roughness', 'height', 'ao')}
    alone = generate(recipe='facade_brick', width=1024, folder=str(out/'alone'), name='W')
    for c, m in project.items():
        check(abs(m['mean'] - alone['stats'][c]['mean']) < 4e-3, f"{c} in a project {m['mean']:.4f}, in one call {alone['stats'][c]['mean']:.4f}")
    material = made.get('material') or made.get('id')
    file = out/'mask.png'
    m = sx.paint3d.export_map(material=material, node='bricks', component='g', file=str(file))
    mode, data = gray(file)
    check(mode.startswith('I') and abs(data.mean() - m['mean']) < 1e-4 and .7 < m['mean'] < .95, f"brick mask alone in 16 bits, mean {m['mean']:.4f}")
    files = sx.paint3d.export(folder=str(out/'export'), name='Wall', presetName='unreal', maps=['BaseColor', 'Normal', 'ORM', 'Height'], height16=True, stats=True)
    check(len(files['files']) == 4 and gray([f for f in files['files'] if 'Height' in f][0])[0].startswith('I'), 'project export: four maps, Height in 16-bit gray')
    normal = [np.asarray(Image.open([f for f in x if '_Normal' in f][0]).convert('RGB'), np.float64) for x in (files['files'], alone['files'])]
    difference = np.abs(normal[0] - normal[1]).mean()
    check(difference < 1.5, f'same normals in a project and in one call (mean difference {difference:.2f} / 255)')
    return made


if __name__ == '__main__':
    vulkan = '--vulkan' in sys.argv
    app = next((a for a in sys.argv[1:] if not a.startswith('--')), ROOT/'build'/'Release')
    with tempfile.TemporaryDirectory(prefix='sx-surfaces-') as folder, Shaderixel(app, vulkan=vulkan, timeout=120) as worker:
        run(worker, folder)
    print(f'{len(failures)} failure(s)')
    sys.exit(bool(failures))
