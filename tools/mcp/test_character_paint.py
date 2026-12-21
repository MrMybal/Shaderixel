"""Windows integration test with a private Paint 3D worker and a generated mesh."""
import argparse
import json
from pathlib import Path
import sys
import tempfile
import time
from PIL import Image, ImageChops

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'sdk/examples'))
from paint3d_batch import Worker


def check(build, work, vulkan):
    # All four slots use identical UVs. Their order differs from tile order.
    slots = ['Eyes', '1004_Mouth', 'Head', 'Body']
    (work / 'test.mtl').write_text(''.join(f'newmtl {s}\nKd 1 1 1\n' for s in slots))
    obj = 'mtllib test.mtl\nvt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n'
    for k, slot in enumerate(slots):
        x = k % 2
        y = k // 2
        obj += f'usemtl {slot}\nv {x} {y} 0\nv {x+1} {y} 0\nv {x+1} {y+1} 0\nv {x} {y+1} 0\n'
        obj += 'f ' + ' '.join(f'{4*k+i}/{i}' for i in range(1, 5)) + '\n'
    (work / 'test.obj').write_text(obj)
    profile = work / 'profile'
    profile.mkdir()
    dest = work / 'output'
    dest.mkdir()
    worker = Worker(build, profile, vulkan=vulkan)
    worker.through = None
    try:
        job = dict(id='Character', source=str(work / 'test.obj'), canonicalCharacter=True, seed=10,
                   channels=['base_color', 'roughness', 'normal', 'occlusion', 'metallic', 'height'],
                   steps=[dict(op='smart_material', params=dict(name='Character_Skin_Realistic',
                                                               dna=dict(melanin=.42)))],
                   textures={'gltf': dict(atlas=False, size='quarter', format='png8')})
        worker.execute(job, dest, dest, lambda *args, **kwargs: print(args, kwargs, flush=True))
        report = json.loads((dest / 'report.json').read_text('utf8'))
        assert report['udims'] == [1001, 1002, 1003, 1004]
        assert len(report['textureSets']) == 4
        files = sorted((dest / 'gltf').glob('*.png'))
        print([p.name for p in files])
        for number in report['udims']:
            assert any(str(number) in p.name for p in files)
        colors = [p for p in files if 'basecolor' in p.name.lower()]
        assert len(colors) == 4
        with Image.open(colors[0]) as ref:
            for path in colors[1:]:
                with Image.open(path) as other:
                    assert ImageChops.difference(ref.convert('RGB'), other.convert('RGB')).getbbox()
        worker.deadline = time.monotonic() + 60
        packed = worker.invoke('shaderixel.character.generate_skin', output=str(work/'mcp'), resolution=128)
        assert packed['tiles'] == 4
        script = worker.invoke('shaderixel.effect_graph_unreal', mode='skin_sss_wrinkles', parent='M_Head', instance='MI_Head')
        compile(script['python'], 'skin.py', 'exec')
        worker.invoke('character.generate_skin', output=str(work/'source'), resolution=1024)
        worker.invoke('paint3d.new', mesh='file', path=job['source'], canonicalCharacter=True,
                      channels=job['channels'], resolution=1024)
        worker.invoke('paint3d.import_maps', characterPack=str(work/'source'), characterMask='Regions0')

        def export_orm(folder):
            result = worker.invoke('paint3d.export', folder=str(work/folder), name='Char', preset=0,
                                   size='quarter', padding=0)
            return {p.stem.split('.')[-1]: p.read_bytes() for p in map(Path, result['files']) if '_ORM.' in p.name}

        before = export_orm('before')
        assert len(before) == 4
        worker.invoke('paint3d.mask', action='add', name='Face only', channel='r', invert=True,
                      udim=1001, delta=.3, blur=32)
        after = export_orm('after')
        assert [k for k in before if before[k] != after[k]] == ['1001']
    finally:
        worker.close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('build', type=Path)
    parser.add_argument('--vulkan', action='store_true')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(dir=args.build.resolve()) as temp:
        check(args.build.resolve(), Path(temp), args.vulkan)
