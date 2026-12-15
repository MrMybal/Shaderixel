"""One intentional failure, then a targeted retry. No installed editor is used."""
import argparse
import hashlib
import json
from pathlib import Path
import sys
import tempfile

sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'sdk/examples'))
from paint3d_batch import run


def check(build, folder, count, work):
    entries = sorted(folder.resolve().glob('SM_HG_*.fbx'))[:count]
    assert len(entries)==count and count > 1
    jobs = [dict(id=p.stem,source=str(p),preview=dict(width=192,height=192,quality=0)) for p in entries]
    broken = count//2
    jobs[broken]['source'] = str(work/'missing.fbx')
    out = work/'jobs'
    assert run(build,jobs,out,False)==1
    def fingerprint(i):
        p = out/jobs[i]['id']/'preview.png'
        return p.stat().st_mtime_ns,hashlib.sha256(p.read_bytes()).digest()
    def states(state):
        return [r['id'] for r in map(json.loads,(out/'jobs.jsonl').read_text('utf-8').splitlines()) if r['state']==state]
    assert states('failed') == [entries[broken].stem], states('failed')
    assert len(states('done'))==count-1
    before = {i:fingerprint(i) for i in range(count) if i!=broken}
    jobs[broken]['source'] = str(entries[broken])
    assert run(build,jobs,out,True)==0
    assert len(states('done'))==count and len(states('starting'))==count+1
    assert before == {i:fingerprint(i) for i in before}
    print('PASS',count-1,'unchanged outputs and one corrected failure')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('build',type=Path)
    parser.add_argument('fbx',type=Path)
    parser.add_argument('--count',type=int,default=50)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='batch-check-',dir=args.build.resolve()) as temp:
        check(args.build.resolve(),args.fbx,args.count,Path(temp))
