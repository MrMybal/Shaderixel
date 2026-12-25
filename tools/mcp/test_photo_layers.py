"""Aligned photos in a batch layer, and the wait for a free graphics card. A ball stands for the face."""
import argparse
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'sdk/examples'))
from gpu_state import Gate
from paint3d_batch import fingerprint, photo_reference, run


def refuses(call, text, kind=ValueError):
    try:
        call()
    except kind as error:
        assert text in str(error), error
        return
    raise AssertionError(f'{text} : not refused')


class FakeCard:
    """Replays loads, one second per look."""
    def __init__(self, loads, free=8000):
        self.loads, self.free, self.now, self.seen = list(loads), free, 0, []

    def sample(self, ours=()):
        self.now += 1
        self.seen.append(set(ours))
        load = self.loads.pop(0) if len(self.loads) > 1 else self.loads[0]
        return dict(load=load, by=['UnrealEditor.exe'] if load else [], free=self.free)


def logic(work):
    aligned = work / 'vues.json'
    one = dict(image='C:/a.png', yaw=.2)
    assert photo_reference(one) is one and photo_reference('C:/v.json') == dict(views='C:/v.json')
    alone = dict(views='C:/v.json', view='face')
    assert photo_reference(alone) is alone
    pair = [dict(alone, weight=3, unitToCm=1), dict(alone, view='profil', mask='C:/m.png')]
    assert photo_reference(pair) == dict(views='C:/v.json', unitToCm=1,
                                         photos=[dict(view='face', weight=3), dict(view='profil', mask='C:/m.png')])
    refuses(lambda: photo_reference([one, alone]), 'photos calées')
    refuses(lambda: photo_reference([alone, dict(alone, view='b', views='C:/w.json')]), 'views doit être le même')
    refuses(lambda: photo_reference([dict(alone, yaw=1)]), 'yaw')
    refuses(lambda: photo_reference([]), 'reference attend')

    # A photo changed behind the same file of aligned photos is another job.
    job = dict(steps=[dict(op='layer', params=dict(reference=str(aligned)))])
    before = fingerprint(job)
    assert len(before['inputs']) == 3
    photo = work / 'profil.png'
    kept = photo.read_bytes()
    photo.write_bytes(kept + b' ')
    after = fingerprint(job)
    photo.write_bytes(kept)
    assert after['recipe'] == before['recipe'] and after['inputs'] != before['inputs'] and fingerprint(job) == before

    def gate(loads, **options):
        card = FakeCard(loads, options.pop('free', 8000))
        return card, Gate(card=card, clock=lambda: card.now, **options)
    told = []
    card, free = gate([3])
    assert free.wait(told.append) == 1 and not told
    # Eight quiet seconds in a row are needed once the card was busy: a short pause of Unreal is not the end.
    card, busy = gate([90, 90, 3, 3, 90, 3])
    assert busy.wait(told.append, {42}) == 6 + 8 - 1 + 1 and told == ['carte graphique occupée à 90 % : UnrealEditor.exe'] and card.seen[0] == {42}
    card, full = gate([0], free=1000, patience=20)
    refuses(lambda: full.wait(told.append), 'Attente de 20 s dépassée : 1000 Mio', TimeoutError)
    assert full.look(memory=False) is None
    refuses(lambda: Gate(card=card, below=0), 'hors limites')
    print('PASS references, fingerprints and wait', flush=True)


def ball(work, n=72):
    rows = []
    for j in range(n + 1):
        for i in range(n + 1):
            a, b = (i / n - .5) * math.tau, (.5 - j / n) * 3.0
            p = [math.sin(a) * math.cos(b), math.cos(a) * math.cos(b), math.sin(b)]
            rows.append('v %.6f %.6f %.6f\nvt %.6f %.6f\nvn %.6f %.6f %.6f\n' % (*[9 * v for v in p], i / n, 1 - j / n, *p))
    for j in range(n):
        for i in range(n):
            a = j * (n + 1) + i + 1
            rows += ['f ' + ' '.join(f'{k}/{k}/{k}' for k in t) + '\n' for t in ((a, a + n + 1, a + 1), (a + 1, a + n + 1, a + n + 2))]
    (work / 'boule.obj').write_text(''.join(rows))
    views = []
    y, x = np.mgrid[0:420, 0:400]
    for name, yaw, light in (('face', 0, 1.), ('profil', .9, .9)):
        wave = np.stack((170 + 30 * np.sin(x / 40), 120 + 20 * np.cos(y / 30), 90 + 10 * np.sin((x + y) / 50)), 2)
        Image.fromarray((wave * light).round().astype(np.uint8)).save(work / (name + '.png'))
        views.append(dict(name=name, image=name + '.png', size_px=[400, 420], pitch=0, yaw=yaw, roll=.05,
                          px_per_cm=18, centre_px=[205, 208], distance_cm=150))
    (work / 'vues.json').write_text(json.dumps(dict(schema='meshshade.photo_views.v1', units='cm', origin=[0, 0, 0],
                                                    pivot=[0, 0, 0], views=views)), 'utf8')
    Image.new('L', (400, 420), 255).save(work / 'tout.png')


def layers(build, work, vulkan):
    views, common = str(work / 'vues.json'), dict(unitToCm=1, meshUp='z')
    reference = {'fichier': str(work / 'metres.json'), 'une': dict(common, views=views, view='face'),
                 'poids': [dict(common, views=views, view='face', weight=1, mask=str(work / 'tout.png')), dict(views=views, view='profil', weight=5)]}
    reference['depliage'] = reference['poids']
    # The file alone uses the units of a model in metres: its own copy of the ball.
    (work / 'metres.json').write_bytes((work / 'vues.json').read_bytes())
    # In a file with Y up, the face looks along +Z.
    lines = []
    for line in (work / 'boule.obj').read_text().splitlines():
        kind, *row = line.split()
        if kind in ('v', 'vn'):
            x, y, z = (float(v) / (100 if kind == 'v' else 1) for v in row)
            row = [f'{v:.8f}' for v in (x, z, y)]
        elif kind == 'f':
            row = row[::-1]
        lines.append(' '.join((kind, *row)))
    (work / 'metres.obj').write_text('\n'.join(lines) + '\n')
    jobs = [dict(id=key, source=str(work / ('metres.obj' if key == 'fichier' else 'boule.obj')), resolution=1024, channels=['base_color'],
                 steps=[dict(op='layer', params=dict(reference=value))], timeout=240,
                 textures={'gltf': dict(size='native', format='png8', atlas=True)}, **({'autoUv': True, 'gltf': {'unitToCm': 1}} if key == 'depliage' else {}))
            for key, value in reference.items()]
    jobs.append(dict(jobs[2], id='refus', steps=[dict(op='layer', params=dict(reference=[dict(views=views, view='dos')]))]))
    card = FakeCard([90, 90, 0])
    assert run(build, jobs, work / 'lot', False, gate=Gate(card=card, clock=lambda: card.now)) == 1
    log = [json.loads(line) for line in (work / 'lot/jobs.jsonl').read_text('utf8').splitlines()]
    failed = [row for row in log if row['state'] == 'failed']
    # The first job waited before its editor started. Then each look leaves out our own process.
    first = [row['state'] for row in log if row['id'] == 'fichier']
    assert first[:5] == ['starting', 'gpu-wait', 'gpu-wait', 'gpu-free', 'import'] and first[-1] == 'done', first
    assert not card.seen[0] and all(card.seen[-3:]) and sum(row['state'] == 'gpu-free' for row in log) == 1
    assert [row['id'] for row in failed] == ['refus'] and 'Vue inconnue' in failed[0]['error'], failed

    def headless(name, **args):
        out = work / ('direct_' + name)
        request = dict(views=views, width=1024, height=1024, output=str(out), **args)
        done = subprocess.run([str(build / 'ShaderixelCli.exe'), '--headless', 'invoke', 'character.project_photos', '-'],
                              input=json.dumps(request), text=True, encoding='utf-8', capture_output=True, timeout=120)
        assert not done.returncode, done.stderr
        with Image.open(out / 'couleur.png') as color, Image.open(out / 'confiance.png') as sure:
            return np.array(color.convert('RGB')).astype(int), np.array(sure).astype(float) / (65535 if sure.mode.startswith('I') else 255)

    def painted(name):
        file = next(p for p in sorted((work / 'lot' / name / 'gltf').glob('*.png')) if 'base' in p.name.lower())
        with Image.open(file) as image:
            return np.array(image.convert('RGB')).astype(int)

    # The layer is what the command without window computes, on the UVs of the file or on new ones.
    model = dict(mesh=str(work / 'boule.obj'), mesh_up='z')
    for name, args in (('fichier', model), ('poids', dict(model, view_weight=dict(face=1, profil=5))),
                       ('depliage', dict(mesh=str(work / 'lot/depliage/Model/Model.gltf'), mesh_up='z', view_weight=dict(face=1, profil=5)))):
        color, sure = headless(name, **args)
        mine = painted(name)
        gap = np.abs(mine - color).max(2)[sure > .99]
        print(f'{name}: {gap.size} texels, worst {gap.max()} levels, {(gap > 1).mean():.1e} over 1', flush=True)
        assert gap.size > 1e5 and (gap > 1).mean() < 2e-3
    assert np.abs(painted('fichier') - painted('poids')).max() > 5
    print('PASS one layer from several aligned photos', flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('build', type=Path, nargs='?', help='Without it, only the logic is checked')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='photos-', dir=args.build and args.build.resolve()) as temp:
        work = Path(temp).resolve()
        ball(work)
        logic(work)
        if args.build:
            layers(args.build.resolve(), work, False)


if __name__ == '__main__':
    main()
