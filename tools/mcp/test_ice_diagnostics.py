"""Read-only validation of source assets. All writes are confined to a fresh QA directory."""
import argparse
import json
from pathlib import Path
import shutil
import struct
import tempfile

import numpy as np
from PIL import Image

from test_api_decals import marker
from test_graph_access import run_instance
from test_ice_profile import fixture
from test_material_inputs import checked, rgb
from test_shaderixel_mcp import provider


def companion(path, overshoot):
    vertices=[(-100.,0.,-100.),(100.,0.,-100.),(100.,0.,100.),(-100.,0.,100.)]
    payload=struct.pack('<4I',0x135295e,4,2,0)
    payload+=b''.join(struct.pack('<fff',*pt) for pt in vertices)+bytes(48)
    payload+=b''.join(struct.pack('<ffff',.5,.4,overshoot if i==2 else .5,.125) for i in range(4))
    payload+=struct.pack('<6I',0,1,2,0,2,3)
    path.write_bytes(payload)


def exercise(build,root,lab,backend,mock):
    marker(root/'start.png')
    size=4096 if lab else 1024
    src=root/'inputs'
    src.mkdir()
    glb=src/('C18.glb' if lab else 'fixture.gltf')
    cv=src/'source.cvmesh'
    if lab:
        base=lab/'Stage/MeshSources/IceDebris/SM_CV2_IceDebris_18/SM_CV2_IceDebris_18'
        shutil.copyfile(base.with_suffix('.glb'),glb)
        shutil.copyfile(base.with_suffix('.cvmesh'),cv)
    else:
        fixture(glb,.5)
        companion(cv,1.0000001192092896)
    project=root/'Ice.sx3d'
    def first(client, cli):
        call=checked(client)
        for label,value,code in [('roundoff',1.0000001192092896,'MaskRoundoff'),('excess',1.05,'MaskOutOfRange'),
                                 ('nan',float('nan'),'MaskNonFinite'),('negative',-1e-7,'MaskRoundoff')]:
            path=src/(label+'.cvmesh')
            companion(path,value)
            original=path.read_bytes()
            r=call('paint3d.ice_validate',companion=str(path))
            assert r['code']==code and r['channels']['B']['firstVertex']==2 and r['invalid']==1,r
            corrected=call('paint3d.ice_validate',companion=str(path),repairRoundoff=True)
            assert corrected['valid']==(code=='MaskRoundoff') and path.read_bytes()==original
        print('PASS strict roundoff, hard error and nonfinite diagnostics')
        if lab:
            for name,index in [('A13',12018),('A16',15354),('A19',37269),('C12',63685)]:
                kind='IceRidge' if name[0]=='A' else 'IceDebris'
                stem=f'SM_CV2_{kind}_{name[1:]}'
                path=lab/'Before/Tools/CelestialV2/MeshSources'/kind/stem/(stem+'.cvmesh')
                r=call('paint3d.ice_validate',companion=str(path),assetId=name)
                assert r['invalid']==1 and r['channels']['B']['firstVertex']==index and r['code']=='MaskRoundoff',r
                assert float(r['channels']['B']['firstValue'])==1.0000001192092896
                assert call('paint3d.ice_validate',companion=str(path),repairRoundoff=True)['repaired']==1
                print('PASS',name,'B',index)
        bad_uv=src/'outside.gltf'
        fixture(bad_uv,.5)
        with bad_uv.with_suffix('.bin').open('r+b') as f:
            f.seek(6*3*4)
            f.write(struct.pack('<f',1.125))
        call('paint3d.new',mesh='file',path=str(bad_uv),resolution=1024,preserveUvs=True)
        invalid=call('paint3d.ice_validate',spanCm=127)
        assert not invalid['valid'] and invalid['code']=='UVOutOfRange',invalid
        big=src/'too-large.png'
        with big.open('xb') as f:
            f.truncate(256*1024*1024+1)
        error=client.tool('paint3d.import_maps',masks=str(big))
        assert error.get('isError') and 'MaskPNGTooLarge' in str(error),str(error)[:300]
        print('PASS UV and PNG size errors distinct')
        params=dict(mesh='file',path=str(glb),resolution=size,preserveUvs=True)
        call('paint3d.new',**params)
        opt=dict(companion=str(cv),assetId='C18',repairRoundoff=not lab)
        v=call('paint3d.ice_validate',**opt,size=size,limit=8)
        assert v['valid'] and v['geometryChecked'],v
        assert not call('paint3d.info')['ice']
        checks=v['projection']
        assert checks['coveredTexels']>0
        if lab:
            assert checks['conflictingTexels']==34 and checks['coveredTexels']==8603140,checks
            entries=list(checks['conflicts'])
            while 'nextOffset' in checks:
                checks=call('paint3d.ice_validate',**opt,size=size,limit=12,offset=checks['nextOffset'])['projection']
                entries.extend(checks['conflicts'])
            assert len({(e['x'],e['y']) for e in entries})==34
            (root/'conflicts.json').write_text(json.dumps(entries,indent=2))
            print('PASS C18',len(entries),'conflicts',entries[0])
            assert sum('A' in e['channels'] for e in entries)==7
            faces=[f['triangle'] for f in max(entries,key=lambda r:abs(r['faces'][0]['thicknessCm']-r['faces'][1]['thicknessCm']))['faces']]
            at2k=call('paint3d.analyze',size=2048,folder=str(root/'c18uv'))
            print('PASS C18 UV analysis 2K',at2k['overlaps'])
            projection2k=call('paint3d.ice_validate',**opt,size=2048)['projection']
            print('C18 2K mask conflicts',projection2k['conflictingTexels'])
            call('paint3d.import_maps',embedded=True)
        else:
            assert client.tool('paint3d.ice',maskSource='cvmesh',companion=str(cv)).get('isError')
            faces=[0]
        result=call('paint3d.ice',**opt,maskSource='cvmesh',overlapPolicy='first',DepthCm=9.2,ScatterStrength=.73,
                    TransmissionTint=[.135,.338,.435],Scale=1,mipBias=1)
        assert result['maskProfile']['validation']['repaired']==(0 if lab else 1)
        call('paint3d.finish',preset='ice',depthCm=8,scatter=.52,frost=.27)
        effective=call('paint3d.info')['effectiveDiffusion']
        assert effective['raster']['source']=='finish' and effective['unreal']['depthCm']==8
        def render(name,**params):
            shot=call('paint3d.preview',width=480,height=360,studio='softbox',**params)
            dst=root/(name+'.png')
            cli.download(shot['reference']['uri'],dst)
            return rgb(dst)
        general=render('finish',viewChannel=19)
        effective=call('paint3d.ice',diffusionSource='ice')['effectiveDiffusion']
        assert abs(effective['raster']['alphaHalfCm']-(31.75 if lab else 50))<.001
        for mode in ('raster','pathtrace','unreal'):
            assert effective[mode]['source']=='ice' and abs(effective[mode]['depthCm']-9.2)<.0001
        assert np.any(render('profile',viewChannel=19)!=general)
        assert np.any(render('with',scatter=True)!=render('without',scatter=False))
        for index,args in enumerate([dict(viewChannel=i) for i in (2,17,18,19,20)]+
                                    [dict(faces=faces),dict(faces=faces,islands=True,viewChannel=20)]):
            shot=call('paint3d.preview',width=480,height=360,**args)
            dst=root/f'channel{index}.png'
            cli.download(shot['reference']['uri'],dst)
            if index<5: assert np.ptp(rgb(dst))>0,index
            if 'faces' in args: assert shot['settings']['selectedFaces']>=len(faces)
        if lab:
            for i,face in enumerate(faces):
                render('face'+str(i),faces=[face],viewChannel=17)
        call('document.save',path=str(project))
        print('PASS scatter preference, views, face selection and save')
    run_instance(build,root,root/'start.png',mock,backend,'free',256,first)
    moved=root/'moved'
    moved.mkdir()
    shutil.copyfile(project,moved/'moved.sx3d')
    for item in src.iterdir():
        item.unlink()
    def second(client,cli):
        call=checked(client)
        r=call('paint3d.info')
        assert r['resources']['masks']['stored'] and r['effectiveDiffusion']['raster']['source']=='ice',r
        if lab:
            assert r['resources']['baseColor']['stored'] and r['resources']['metalRough']['stored']
        shot=call('paint3d.preview',width=480,height=360,viewChannel=17)
        cli.download(shot['reference']['uri'],moved/'mask.png')
        assert np.array_equal(rgb(moved/'mask.png'),rgb(root/'channel1.png'))
        folder=moved/'export'
        manifest=call('paint3d.export_unreal',materialOnly=True,folder=str(folder))
        m=json.loads(Path(manifest['manifest']).read_text('utf8'))
        assert abs(m['material']['scalars']['DepthCm']-9.2)<.0001
        assert abs(m['material']['scalars']['ScatterStrength']-.73)<.0001
        print('PASS moved project without original GLB/CV, identical thickness and UE parameters')
        if lab:
            path=Path('Strata/SM_CV2_Strata_08/SM_CV2_Strata_08.glb')
            call('paint3d.new',mesh='file',path=str(lab/'Stage/MeshSources'/path),resolution=2048,preserveUvs=True)
            changes=call('paint3d.analyze',size=2048,folder=str(root/'stretch'),
                         beforeMesh=str(lab/'Before/Tools/CelestialV2/MeshSources'/path))
            stats=changes['densityChange']
            assert stats['maxAnisotropy']>1.01
            print('PASS F08',stats)
            for name,ang in [('below',-1.23),('side',0)]:
                shot=call('paint3d.preview',width=720,height=520,viewChannel=20,yaw=-1.42,pitch=ang,
                          studio='softbox',supersample=2)
                cli.download(shot['reference']['uri'],root/(name+'.png'))
    run_instance(build,moved,moved/'moved.sx3d',mock,backend,'free',size,second)


def batch_checks(build,root,lab):
    import sys
    sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'sdk/examples'))
    from paint3d_batch import run
    model=root/'batch.gltf'
    fixture(model,.125)
    source=root/'batch.cvmesh'
    companion(source,1.0000001192092896)
    untouched=source.read_bytes()
    default=dict(source=str(model),resolution=1024,timeout=300,project=True)
    jobs=[dict(default,id='valid'),dict(default,id='retry',
        ice=dict(maskSource='cvmesh',companion=str(source),overlapPolicy='first'))]
    out=root/'batch'
    assert run(build,jobs,out,False)==1
    result=out/'valid/valid.sx3d'
    stamp=result.stat().st_mtime_ns
    history=list(map(json.loads,(out/'jobs.jsonl').read_text('utf8').splitlines()))
    assert not any(e['id']=='retry' and e['state']=='import' for e in history)
    assert any(e.get('report',{}).get('code')=='MaskRoundoff' for e in history)
    jobs[1]['ice']['repairRoundoff']=True
    jobs[1]['saveCorrectedCompanion']=True
    jobs[1]['iceReview']=True
    assert run(build,jobs,out,True)==0
    assert stamp==result.stat().st_mtime_ns and source.read_bytes()==untouched
    expected=bytearray(untouched)
    struct.pack_into('<f',expected,16+24*4+16*2+8,1.)
    assert (out/'retry/Corrected/0.cvmesh').read_bytes()==expected
    print('PASS preflight before import, corrected copy, unrelated output untouched')
    if lab:
        job=json.loads((lab/'Finishes/C18/recipe.json').read_text('utf-8-sig'))[0]
        base=lab/'Stage/MeshSources/IceDebris/SM_CV2_IceDebris_18/SM_CV2_IceDebris_18'
        job.update(source=str(base.with_suffix('.glb')),iceReview=True,timeout=540)
        for step in job['steps']:
            if step['op']=='ice':
                step['params'].update(companion=str(base.with_suffix('.cvmesh')),diffusionSource='ice')
        assert run(build,job,root/'review',False)==0
        record=json.loads((root/'review/C18/report.json').read_text('utf8'))
        assert record['iceReview']['listed']==34
        assert record['effectiveDiffusion']['raster']['source']=='ice'
        print('PASS complete C18 batch review')


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('build',type=Path)
    parser.add_argument('--backend',default='d3d12')
    parser.add_argument('--lab',type=Path)
    parser.add_argument('--batch',action='store_true')
    parser.add_argument('--output',type=Path)
    args=parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='ice-qa-',dir=args.build.resolve()) as tmp, provider() as mock:
        work=Path(tmp)
        if args.output:
            work=args.output.resolve()
            work.mkdir()
        if args.batch:
            batch_checks(args.build.resolve(),work,args.lab)
        else:
            exercise(args.build.resolve(),work,args.lab,args.backend,mock)
