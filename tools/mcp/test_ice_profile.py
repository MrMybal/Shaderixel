"""Check explicit ice mask semantics, raster preview, Unreal export and reopening."""
import argparse
import json
from pathlib import Path
import struct
import tempfile

import numpy as np
from PIL import Image

from test_api_decals import marker
from test_graph_access import run_instance
from test_material_inputs import checked
from test_shaderixel_mcp import provider


def fixture(path, alpha):
    chunks, views, attrs, accessors = [], [], {}, []
    for name, kind, data in [
            ('POSITION','VEC3',[-1,-1,0,1,-1,0,1,1,0,-1,-1,0,1,1,0,-1,1,0]),
            ('TEXCOORD_0','VEC2',[0,0,1,0,1,1,0,0,1,1,0,1]),
            ('COLOR_0','VEC4',[.5,.4,.7,alpha]*6)]:
        index = len(chunks)
        raw = struct.pack('<'+'f'*len(data),*data)
        views.append(dict(buffer=0,byteOffset=sum(map(len,chunks)),byteLength=len(raw)))
        accessors.append(dict(bufferView=index,componentType=5126,count=6,type=kind))
        attrs[name] = index
        chunks.append(raw)
    blob = b''.join(chunks)
    path.with_suffix('.bin').write_bytes(blob)
    path.write_text(json.dumps(dict(asset=dict(version='2.0'),scene=0,scenes=[dict(nodes=[0])],nodes=[dict(mesh=0)],
                                    buffers=[dict(uri=path.with_suffix('.bin').name,byteLength=len(blob))],
                                    bufferViews=views,accessors=accessors,meshes=[dict(primitives=[dict(attributes=attrs)])])))


def test(build, work, dest, mesh, backend, mock):
    start = work/'start.png'
    marker(start)
    size = 4096 if mesh else 1024
    project = work/'Ice.sx3d'
    if not mesh:
        mesh_file = work/'fixture.gltf'
        fixture(mesh_file,.25)
    else:
        mesh_file = mesh.resolve()
    def first(client, cli):
        call = checked(client)
        call('paint3d.new',mesh='file',path=str(mesh_file),name='Ice',resolution=size,preserveUvs=True,
             channels=['base_color','roughness','metallic','normal','occlusion'])
        print('COLOR_0',call('paint3d.info')['color0'])
        if mesh:
            assert client.tool('paint3d.ice',maskSource='COLOR_0',spanCm=640).get('isError')
            options = dict(maskSource='cvmesh',companion=str(mesh_file.with_suffix('.cvmesh')),overlapPolicy='first')
            call('paint3d.import_maps',embedded=True)
        else:
            options = dict(maskSource='COLOR_0',spanCm=640)
        result = call('paint3d.ice',**options,mipBias=1,ScatterStrength=.83,DepthCm=40,TransmissionTint=[.1,.6,1])
        profile = result['maskProfile']
        print('profile',profile)
        assert profile['maskProfile']=='qanga.ice.v1' and profile['alphaUsage']=='data'
        assert result['ice']['allowedMips']==(12 if mesh else 10)
        assert call('paint3d.ice',mipBias=0)['ice']['targetSize']==size
        assert call('paint3d.ice',mipBias=1)['ice']['targetSize']==size//2
        for channel in 'rgba':
            response = call('paint3d.mask_preview',channel=channel)
            cli.download(response['reference']['uri'],dest/f'{channel}.png')
        if not mesh:
            assert profile['constantAlpha']
            with Image.open(dest/'a.png') as im:
                assert np.all(np.asarray(im)[:,:,:3]==64)
            for scale in (2,1):
                call('paint3d.ice',Scale=scale)
                sample = call('paint3d.mask_preview',channel='a',x=42,y=42)['settings']
                assert abs(sample['thicknessCm']-(64/255)**2*640*scale) < .001
                assert not sample['saturated']
            assert client.tool('paint3d.mask_preview',channel='a',x=1024,y=0).get('isError')
        snapshots = []
        for i, scatter in enumerate([False,True,False]):
            shot = call('paint3d.preview',width=800,height=600,yaw=.65,pitch=.38,quality=1,exposure=0,scatter=scatter)
            assert bool(shot['settings']['scatterStrength']) == scatter
            target = dest/f'preview{i}.png'
            cli.download(shot['reference']['uri'],target)
            snapshots.append(target.read_bytes())
        assert snapshots[0] == snapshots[2] and snapshots[0] != snapshots[1]
        call('document.save',path=str(project))
        print('PASS preview and save')
        return profile
    def second(client, cli):
        call = checked(client)
        info = call('paint3d.info')
        assert info['maskProfile']==profile
        result = call('paint3d.export_unreal',materialOnly=True,folder=str(dest/'UE'),onConflict='newRevision')
        path = Path(result['manifest'])
        manifest = json.loads(path.read_text('utf-8'))
        assert manifest['maskProfile']==profile and manifest['material']['shadingModel']=='Subsurface'
        assert 'M_ShaderixelIce' in result['expectedParent']
        assert all(m['mipBias']==1 for m in manifest['textures'])
        with Image.open(next(path.parent.glob('*_IceMask.png'))) as rgba, Image.open(dest/'a.png') as alpha:
            assert np.array_equal(np.asarray(rgba)[:,:,3],np.asarray(alpha)[:,:,0])
        call('paint3d.ice',enabled=False)
        assert not call('paint3d.info')['ice']['enabled']
        print('PASS reopened and exported',path)
    profile = run_instance(build,work,start,mock,backend,'free',256,first)
    reopened = work/'reopen'
    reopened.mkdir()
    run_instance(build,reopened,project,mock,backend,'free',size,second)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('build',type=Path)
    parser.add_argument('--backend',default='d3d12',choices=['d3d12','vulkan'])
    parser.add_argument('--glb',type=Path)
    parser.add_argument('--keep',type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='ice-',dir=args.build.resolve()) as temp, provider() as mock:
        dest = args.keep.resolve() if args.keep else Path(temp)/'out'
        dest.mkdir()
        test(args.build.resolve(),Path(temp),dest,args.glb,args.backend,mock)
