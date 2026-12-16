"""Production tests. Never use an existing editor instance or output folder."""
from pathlib import Path
import argparse
import json
import tempfile
import time

import numpy as np
from PIL import Image
from test_api_decals import marker
from test_graph_access import run_instance
from test_material_inputs import checked, rgb
from test_shaderixel_mcp import provider


def exercise(build, backend, root, mock):
    root.mkdir(exist_ok=True)
    start = root / 'marker.png'
    marker(start)
    size=1024
    y,x=np.indices((size,size))
    mask=(x>511).astype('uint8')*255
    for name,color in [('masks',(mask,255-mask,mask)),('orm',(mask*0+210,mask*0+80,mask*0+145)),
                       ('baseColor',(mask*0+60,mask*0+40,mask*0+20)),('height',(mask,mask,mask)),
                       ('normal',(mask*0+152,mask*0+131,mask*0+252)),('emissive',(mask*0,mask*0,mask*0))]:
        Image.fromarray(np.stack(color,axis=2)).save(root/(name+'.png'))

    def verify(client, cli):
        call=checked(client)
        def preview(name, **args):
            result=call('paint3d.preview',width=256,height=256,studio='softbox',**args)
            path=root/(name+'.png')
            cli.download(result['reference']['uri'],path)
            return rgb(path).astype(float),result["settings"]
        call('paint3d.new',mesh='sphere',resolution=size)
        rows=call('paint3d.smart_material',action='list')['library']
        presets=[r['preset'] for r in rows if r.get('preset')]
        assert len(set(presets))>=22
        assert call('paint3d.smart_material',action='describe',name='nacre')['layers'][0]['procedural']
        nacre=call('paint3d.generate',materials=['nacre'],dryRun=True)
        assert nacre['finish']['iridescence']>.5
        request=dict(materials=['painted_steel'],seed=57,environment='marine',wear=0)
        plan=call('paint3d.generate',dryRun=True,**request)
        assert plan['texelsPerCm']>0 and plan['layers']==1
        graph=plan['recipe']['layers'][0]['procedural']
        state=call('paint3d.generate',**request)
        layer=state['materials'][0]
        read=call('paint3d.procedural',material=layer)
        assert read['graph']==graph
        nodes=graph['nodes']+[dict(id='repeat',effect='sx_detile',params=dict(tiles=2),inputs=['surface'])]
        call('paint3d.procedural',material=layer,nodes=nodes)
        a,_=preview('surface')
        assert np.ptp(a)>25
        call('paint3d.pom',enabled=True,scale=.055,minSteps=12,maxSteps=48)
        call('paint3d.finish',preset='standard',microRelief=.25)
        ray=dict(renderer='pathtrace',samples=6,bounces=3,denoise=0)
        flat,_=preview('flat',parallax=False,**ray)
        relief,settings=preview('relief',parallax=True,**ray)
        assert settings['pom']['active'] and np.mean(abs(relief-flat))>.04
        print('PASS 22 presets, graph roundtrip, GPU POM',np.mean(abs(relief-flat)))
        for index,mode in enumerate(('mesh','projected')):
            item=call('decal.add',path=str(start),name='Mark',mode=mode,center=[0,0,-.94],
                      normal=[0,0,-1],width=1.1,height=1.1,depth=.9)
            stamped,settings=preview('mark'+str(index),**ray)
            assert settings['decals']==1 and np.mean(abs(stamped-relief))>.12
            call('decal.delete',id=item['id'])
        print('PASS mesh and projected decals on GPU rays')
        out=call('paint3d.export_unreal',folder=str(root/'Unreal'),materialOnly=True,detail=True,
                 detailScale=128,variation=.5,variationSeed=57,shareTextures=True)
        desc=json.loads(Path(out['manifest']).read_text('utf8'))
        assert desc['material']['surfaceVersion']==2 and desc['material']['scalars']['MicroRelief']==.25
        call('paint3d.new',mesh='cube',resolution=size,channels=['base_color','roughness','normal','metallic','height','occlusion','emissive'])
        files={key:str(root/(key+'.png')) for key in ('masks','orm','baseColor','normal','emissive','height')}
        call('paint3d.import_maps',normalConvention='DirectX',**files)
        correction=dict(delta=.1,metallicDelta=-.2,heightDelta=.1,aoDelta=-.25,baseColorDelta=[.2,.1,0],
                        emissiveDelta=[.25,0,0],normalStrength=.5,coatDelta=.4,transmissionDelta=.1,scatterDelta=.1)
        m=call('paint3d.mask',action='add',name='Cuivre',channel='r',**correction)['masks'][0]
        call('paint3d.pom',enabled=True)
        call('document.save',path=str(root/'masked.sx3d'))
        return m['id']

    mid=run_instance(build,root,start,mock,backend,'free',256,verify)
    work=root/'reopened'
    work.mkdir()
    def second(client,cli):
        call=checked(client)
        for label,enabled in [('active',True),('off',False),('restored',True)]:
            if label!='active':
                call('paint3d.mask',action='update',id=mid,enabled=enabled)
            path=work/label
            call('paint3d.export_unreal',folder=str(path),materialOnly=True)
            a=rgb(next(path.glob('*_ORM.png')))
            assert np.max(abs(a[:,0].astype(int)-[210,80,145]))<=1
            assert np.max(abs(a[:,900].astype(int)-([146,106,94] if enabled else [210,80,145])))<=1
            b=rgb(next(path.glob('*_BaseColor.png')))
            assert np.max(abs(b[:,900].astype(int)-([111,66,20] if enabled else [60,40,20])))<=1
            assert bool(list(path.glob('*_Optics.png')))==enabled
            if label=='restored':
                for role in ['ORM','Normal','BaseColor','Height','Emissive','Optics']:
                    assert np.array_equal(rgb(next(path.glob('*_'+role+'.png'))),rgb(next((work/'active').glob('*_'+role+'.png')))),role
        print('PASS PBR, optical masks, disabled state and reopen')
        call('paint3d.new',mesh='cube',resolution=1024)
        plan=call('paint3d.generate',materials=['painted_steel'],environment='marine',wear=.62,seed=18)
        for i in range(600):
            if not call('paint3d.bake',kind='smart_masks',action='status')['running']:
                break
            time.sleep(.1)
        assert call('paint3d.info')['smartMaps']['available']
        assert len(plan['materials'])==8,plan
        data=call('paint3d.preview',width=384,height=384,studio='grazing')
        cli.download(data['reference']['uri'],work/'marine.png')
        print('PASS generated marine coating and physical masks')

        points='v 0 0 0\nv 1 0 0\nv 0 1 0\nv 1 1 0\nv 2 0 0\nv 2 1 0\n'
        faces='f 1/1 2/2 4/4 3/3\nf 2/2 5/5 6/6 4/4\n'
        for name,scale in [('target',.5),('source',1)]:
            uv=''.join(f'vt {x*scale} {y}\n' for x,y in [(0,0),(1,0),(0,1),(1,1),(2,0),(2,1)])
            (work/(name+'.obj')).write_text(points+uv+faces,encoding='ascii')
        for udim,col in [(1001,(255,0,0)),(1002,(0,255,0))]:
            Image.new('RGB',(16,16),col).save(work/f'slot-0.{udim}.baseColor.png')
        call('paint3d.new',mesh='file',path=str(work/'target.obj'),resolution=1024,preserveUvs=True)
        transfer=call('paint3d.reproject',folder=str(work/'transfer'),sourceMesh=str(work/'source.obj'),
                      sourceFolder=str(work),embedded=False)
        assert transfer['missRate']<.01 and len(transfer['sets'])==2,transfer
        pixels=rgb(Path(transfer['maps']['baseColor']))
        assert list(pixels[500,250])==[255,0,0] and list(pixels[500,770])==[0,255,0]
        baseline=work/'baseline'
        baseline.mkdir()
        image=Image.new('RGBA',(1024,1024),(26,48,121,197))
        image.save(baseline/'baseColor.png')
        patch=Image.new('L',(1024,1024),0)
        patch.paste(255,(25,25,240,240))
        patch.save(work/'selection.png')
        local=call('paint3d.reproject',folder=str(work/'local'),sourceMesh=str(work/'source.obj'),
                   sourceFolder=str(work),embedded=False,selectionMask=str(work/'selection.png'),baselineFolder=str(baseline))
        stats=local['local']['maps']['baseColor']
        assert stats['changed']==215*215 and not stats['changedOutsideSelection'] and stats['preventedChanges']>0
        with Image.open(local['maps']['baseColor']) as im:
            result=np.asarray(im.convert('RGBA'))
        outside=np.asarray(patch)==0
        assert np.array_equal(result[outside],np.asarray(image)[outside])
        assert np.all(result[~outside,:3]==[255,0,0])
        print('PASS local reprojection, all protected RGBA bytes identical')
        call('paint3d.import_maps',**transfer['maps'])
        print('PASS two source UDIMs to one target atlas and import')
    run_instance(build,work,root/'masked.sx3d',mock,backend,'free',size,second)


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('build',type=Path)
    parser.add_argument('--backend',default='d3d12',choices=['d3d12','vulkan'])
    parser.add_argument('--output',type=Path)
    args=parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='surface-',dir=args.build.resolve()) as temp, provider() as mock:
        root=Path(temp)
        if args.output:
            root=args.output.resolve()
            root.mkdir(parents=True)
        exercise(args.build.resolve(),args.backend,root,mock)
