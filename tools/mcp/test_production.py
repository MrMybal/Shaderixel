"""Integration test for the Paint 3D production operations on both backends."""
import argparse
import json
from pathlib import Path
import tempfile

import numpy as np
from PIL import Image
from test_api_decals import marker
from test_graph_access import run_instance
from test_material_inputs import checked, rgb
from test_shaderixel_mcp import provider


def fixture(root):
    for name,z,mirror in [('part_low',0,False),('part_high',.01,True),('cage',.02,False),('short',.002,False)]:
        vertices = [(-1,-1),(1,-1),(1,1),(-1,1)]
        text = f'o {name}\n' + ''.join(f'v {x} {y} {z}\n' for x,y in vertices)
        text += ''.join(f'vt {(1-x if mirror else 1+x)/2} {(1+y)/2}\n' for x,y in vertices)
        (root/(name+'.obj')).write_text(text+'vn 0 0 1\nf 1/1/1 2/2/1 3/3/1\nf 1/1/1 3/3/1 4/4/1\n')
    pixels = np.zeros((128,128,3),dtype=np.uint8)
    pixels[:,:64]=[210,40,20]
    pixels[:,64:]=[40,50,175]
    Image.fromarray(pixels).save(root/'base.png')
    pixels[:]=[204,128,230]
    Image.fromarray(pixels).save(root/'normal.png')


def exercise(build, backend, root, mock):
    start = root/'start.png'
    marker(start)
    fixture(root)

    def verify(client, cli):
        call = checked(client)
        call('paint3d.new',mesh='file',path=str(root/'part_low.obj'),preserveUvs=True,
             channels=['base_color','roughness','normal','metallic','height','occlusion'],resolution=1024)
        args = dict(sourceMesh=str(root/'part_high.obj'),baseColor=str(root/'base.png'),
                    normal=str(root/'normal.png'),normalConvention='DirectX',matchByName=True)
        a = call('paint3d.analyze',folder=str(root/'uv'),size=128)
        assert a['coverage']==1 and not a['overlaps'], a
        bad = call('paint3d.reproject',folder=str(root/'bad'),cage=str(root/'short.obj'),**args)
        assert bad['missRate']==1,bad
        for label,extra in [('auto',{}),('manual',dict(cage=str(root/'cage.obj')))]:
            data = call('paint3d.reproject',folder=str(root/label),**args,**extra)
            print(label,data['missed'],data['overlaps'])
            assert not data['missed'] and data['covered']==1024**2, data
            maps=data['maps']
            color=rgb(maps['baseColor'])
            assert list(color[64,32])==[40,50,175] and list(color[64,-32])==[210,40,20]
            assert rgb(maps['normal'])[32,32,0]<60
        assert client.tool('paint3d.reproject',folder=str(root/'auto'),**args).get('isError')
        call('paint3d.import_maps',**maps)
        print('PASS transfer and DirectX frame')
        call('paint3d.new',mesh='sphere',resolution=1024)
        before=call('paint3d.info')['camera']
        a=call('paint3d.projection',baseColor=args['baseColor'],normal=args['normal'],space='world',periodCm=60,unitToCm=100)
        call('paint3d.projection',material=a['material'],rotateX=20,xCm=8)
        m1=call('paint3d.material',action='fill',roughness=.7)['id']
        m2=call('paint3d.material',action='fill',roughness=.35)['id']
        spec=dict(type='streaks',material=m1,seed=15,detailScale=40,detailMix=.35,direction='-Y')
        call('paint3d.generator',**spec)
        call('paint3d.generator',type='anchor',material=m2,source=m1,anchor=1)
        assert client.tool('paint3d.generator',type='anchor',material=m1,source=m2).get('isError')
        for seed in [15,16,15]:
            call('paint3d.generator',**dict(spec,seed=seed))
            mask=call('paint3d.mask_preview',material=m1)
            path=root/f'mask-{seed}.png'
            cli.download(mask['reference']['uri'],root/'repeat.png' if path.exists() else path)
        assert np.array_equal(rgb(root/'mask-15.png'),rgb(root/'repeat.png'))
        assert not np.array_equal(rgb(root/'mask-15.png'),rgb(root/'mask-16.png'))
        print('PASS projection, noise, anchor')
        ref=call('paint3d.project_reference',image=args['baseColor'],yaw=.25,pitch=.2,distance=3.0,fov=.8)
        assert 0<ref['visible']<1024**2/2,ref
        print('PASS front-only projection',ref['visible'])
        for preset in ['standard','nacre','frost','pathtrace']:
            if preset!='pathtrace':
                call('paint3d.finish',preset=preset)
            renderer='pathtrace' if preset=='pathtrace' else 'raster'
            result=call('paint3d.preview',renderer=renderer,width=256,height=256,samples=4,lightYaw=.7,lightPitch=.4)
            assert result['settings']['renderer']==renderer
            path=root/(preset+'.png')
            cli.download(result['reference']['uri'],path)
            data=rgb(path)
            print(preset,data.shape,round(data.mean(),3))
            assert data.shape==(256,256,3) and np.ptp(data)>20
        assert not np.array_equal(rgb(root/'standard.png'),rgb(root/'nacre.png'))
        assert before==call('paint3d.info')['camera']
        print('PASS raster/RT and camera restore')
        call('paint3d.finish',preset='nacre')
        result=call('paint3d.export_gltf',folder=str(root/'package'),unitToCm=100)
        model=Path(result['model'])
        doc=json.loads(model.read_text('utf-8'))
        assert len(doc['extensionsUsed'])==3 and doc['materials'][0]['alphaMode']=='OPAQUE'
        for data in doc['images']+doc['buffers']:
            assert (model.parent/data['uri']).is_file()
        call('paint3d.new',mesh='file',path=str(model),resolution=1024,preserveUvs=True)
        assert call('paint3d.info')['mesh']
        print('PASS glTF export and reopen')
    run_instance(build,root,start,mock,backend,'free',256,verify)


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('build',type=Path)
    parser.add_argument('--backend',default='d3d12')
    args=parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='production-',dir=args.build.resolve()) as temp, provider() as mock:
        exercise(args.build.resolve(),args.backend,Path(temp),mock)
