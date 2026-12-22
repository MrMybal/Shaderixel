"""Several materials with repeated UVs, factors, texture transforms and missing maps, to one atlas. Then batch resume.

python tools/mcp/test_source_atlas.py <application folder> [--vulkan]
"""
import argparse
import io
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time

import numpy as np
from PIL import Image

sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'sdk/examples'))
import paint3d_batch as batch

N=256
FACTORS=[((.9,.5,.25),.8,.5),((1,1,1),1,1),((.2,.6,.1),.35,.75)]
SCALE,OFFSET=(2,3),(.3,-.4)


def srgb(x):
    return np.where(x<=.0031308,x*12.92,1.055*np.maximum(x,1e-9)**(1/2.4)-.055)


def linear(x):
    return np.where(x<=.04045,x/12.92,((x+.055)/1.055)**2.4)


def code(u,v):
    """Smooth periodic colors: each value gives back a position in the tile, whatever the filtering."""
    a,b=2*np.pi*u,2*np.pi*v
    return np.stack([.5+.4*np.cos(a),.5+.4*np.sin(a),.5+.4*np.cos(b)],-1),np.stack([np.ones_like(a),.5+.4*np.sin(b),.5+.4*np.cos(b)],-1)


def model(path):
    """Three quads in a row: UVs across tile limits, UVs moved by the material, no texture at all."""
    points,uvs,prims=[],[],[]
    for i,(low,high) in enumerate([((-1.3,-.7),(1.4,1.2)),((0,0),(1,1)),((0,0),(1,1))]):
        points.append([(i,0,0),(i+1,0,0),(i+1,1,0),(i,1,0)])
        uvs.append([(low[0],high[1]),(high[0],high[1]),(high[0],low[1]),(low[0],low[1])])
    c=(np.arange(N)+.5)/N
    base,orm=code(*np.meshgrid(c,c))
    chunks,views=bytearray(),[]

    def view(data):
        while len(chunks)%4:
            chunks.append(0)
        views.append(dict(buffer=0,byteOffset=len(chunks),byteLength=len(data)))
        chunks.extend(data)
        return len(views)-1

    images=[]
    for pixels in (srgb(base),orm):
        data=io.BytesIO()
        Image.fromarray(np.uint8(np.round(pixels*255))).save(data,'png')
        images.append(dict(bufferView=view(data.getvalue()),mimeType='image/png'))
    accessors=[]

    def accessor(array,kind,component):
        entry=dict(bufferView=view(array.tobytes()),componentType=component,count=len(array),type=kind)
        if kind=='VEC3':
            entry.update(min=array.min(0).tolist(),max=array.max(0).tolist())
        accessors.append(entry)
        return len(accessors)-1

    materials=[]
    for i,(color,rough,metal) in enumerate(FACTORS):
        pbr=dict(baseColorFactor=[*color,1],roughnessFactor=rough,metallicFactor=metal)
        if i<2:
            for key,index in (('baseColorTexture',0),('metallicRoughnessTexture',1)):
                pbr[key]=dict(index=index)
                if i==1:
                    pbr[key]['extensions']={'KHR_texture_transform':dict(scale=SCALE,offset=OFFSET)}
        materials.append(dict(name=('Quai','Tole','Joint')[i],pbrMetallicRoughness=pbr))
        prims.append(dict(material=i,indices=accessor(np.array([0,1,2,0,2,3],'<u4')[:,None],'SCALAR',5125),attributes=dict(
            POSITION=accessor(np.array(points[i],'<f4'),'VEC3',5126),NORMAL=accessor(np.array([[0,0,1]]*4,'<f4'),'VEC3',5126),
            TEXCOORD_0=accessor(np.array(uvs[i],'<f4'),'VEC2',5126))))
    while len(chunks)%4:
        chunks.append(0)
    doc=dict(asset=dict(version='2.0'),extensionsUsed=['KHR_texture_transform'],scene=0,scenes=[dict(nodes=[0])],nodes=[dict(mesh=0)],
             meshes=[dict(primitives=prims)],materials=materials,textures=[dict(source=0),dict(source=1)],images=images,
             accessors=accessors,bufferViews=views,buffers=[dict(byteLength=len(chunks))])
    text=json.dumps(doc).encode()
    text+=b' '*(-len(text)%4)
    path.write_bytes(struct.pack('<4sII',b'glTF',2,28+len(text)+len(chunks))+struct.pack('<I4s',len(text),b'JSON')+text+
                     struct.pack('<I4s',len(chunks),b'BIN\0')+chunks)
    return [np.array(uv) for uv in uvs]


def pixels(path):
    with Image.open(path) as image:
        return np.asarray(image.convert('RGB'))/255.


def check_atlas(folder, uvs):
    """The exported mesh tells where each point of the model landed."""
    v,vt,faces=[],[],[]
    for line in next(folder.glob('*.obj')).read_text('utf-8').splitlines():
        word=line.split()
        if line.startswith('v '):
            v.append([float(x) for x in word[1:4]])
        elif line.startswith('vt '):
            vt.append([float(x) for x in word[1:3]])
        elif line.startswith('f '):
            faces.append([[int(x)-1 for x in corner.split('/')[:2]] for corner in word[1:4]])
    v,vt=np.array(v),np.array(vt)
    assert len(faces)==6
    origin,span=v.min(0),np.ptp(v,0)
    base,orm=pixels(next(folder.glob('*_BaseColor.png'))),pixels(next(folder.glob('*_ORM.png')))
    size,worst=base.shape[0],0
    rng=np.random.default_rng(1)
    for face in faces:
        p=(v[[c[0] for c in face]]-origin)/np.where(span>1e-9,span,1)*[3,1,0]
        t=vt[[c[1] for c in face]]
        t[:,1]=1-t[:,1]
        for w in rng.dirichlet([3,3,3],60):
            texel=np.floor(w@t*size)
            # Barycentrics of the texel centre, then its place on the model.
            m=np.array([t[1]-t[0],t[2]-t[0]]).T
            a,b=np.linalg.solve(m,(texel+.5)/size-t[0])
            if min(a,b,1-a-b)<.03:
                continue
            x,y,_=(1-a-b)*p[0]+a*p[1]+b*p[2]
            quad=int(min(2,x))
            corners=uvs[quad]
            u=corners[0][0]+(corners[1][0]-corners[0][0])*(x-quad)
            s=corners[0][1]+(corners[3][1]-corners[0][1])*y
            if quad==1:
                u,s=u*SCALE[0]+OFFSET[0],s*SCALE[1]+OFFSET[1]
            color,rough,metal=FACTORS[quad]
            expected,packed=code(np.array(u),np.array(s)) if quad<2 else (np.ones(3),np.ones(3))
            row,col=int(texel[1]),int(texel[0])
            worst=max(worst,abs(linear(base[row,col])-expected*color).max(),abs(orm[row,col]-packed*[1,rough,metal]).max())
    assert worst<.02,worst
    return worst


def exercise(app, root, vulkan):
    source=root/'Quai.glb'
    uvs=model(source)
    profile=root/'profile'
    profile.mkdir()
    worker=batch.Worker(app,profile,vulkan=vulkan)
    worker.deadline=time.monotonic()+120
    try:
        while not worker.descriptor.is_file():
            assert worker.process.poll() is None
        call=worker.invoke
        report=call('paint3d.check_source',path=str(source))
        assert report['recommended']=='reproject' and not report['paths']['import_maps'],report
        assert [m['crossingTriangles'] for m in report['materials']]==[2,0,0]
        assert [m['maps']['baseColor'] for m in report['materials']]==['embedded','repeated','factor']
        print('PASS source report before any project')
        call('paint3d.new',mesh='file',path=str(source),resolution=1024,autoUv=True)
        try:
            call('paint3d.reproject',folder=str(root/'strict'),sourceMesh=str(source),addressing='udim')
            raise AssertionError('straddling UDIM faces accepted')
        except RuntimeError as error:
            assert '2 faces sur 2' in str(error) and 'Quai' in str(error),error
        print('PASS strict UDIM names the material and its faces')
        shot=call('paint3d.preview',width=128,height=128,quality=0)['reference']['uri']
        image=root/'preview.png'
        call('download',uri=shot,file=image)
        first=image.read_bytes()
        command=[str(worker.cli),'--instance',str(worker.process.pid),'download',shot,str(image)]
        image.write_bytes(b'old')
        refused=subprocess.run(command,env=worker.env,capture_output=True,text=True)
        assert refused.returncode and 'FileExists' in refused.stderr+refused.stdout and image.read_bytes()==b'old'
        subprocess.run(command+['--overwrite'],env=worker.env,capture_output=True,check=True)
        assert image.read_bytes()==first and not list(root.glob('*.part-*'))
        print('PASS download keeps or replaces a file as asked')
    finally:
        worker.close()

    if vulkan:
        plain=batch.Worker
        batch.Worker=lambda *a,**k: plain(*a,**dict(k,vulkan=True))
    out=root/'lot'
    job=dict(id='Quai',source=str(source),resolution=1024,maps=dict(embedded=True),project=True,unreal={})
    states=lambda: [(e['id'],e['state'],e.get('error','')) for e in map(json.loads,(out/'jobs.jsonl').read_text('utf-8').splitlines())]
    assert batch.run(app,[job],out,False)==1
    assert '"atlas": true' in states()[-1][2] and not any(s=='import' for _,s,_ in states()),states()
    print('PASS incompatible recipe refused before the import')
    job['atlas']=True
    assert batch.run(app,[job],out,False,resume=True)==0
    dest=out/'Quai'
    done=json.loads((dest/'report.json').read_text('utf-8'))
    transfer=next(s['result'] for s in done['steps'] if s['op']=='reproject')
    assert transfer['method']=='sameGeometry' and not transfer['missed'],transfer
    print('PASS atlas of three materials, worst difference %.4f'%check_atlas(dest/'Unreal',uvs))
    manifest=json.loads(next((dest/'Unreal').glob('*.sxmat.json')).read_text('utf-8'))
    assert (dest/'Unreal'/manifest['sourceRelative']).resolve()==(dest/'Quai.sx3d').resolve() and (dest/'Quai.sx3d').is_file()
    print('PASS manifest finds its project by a relative path')

    stamp=(dest/'report.json').stat().st_mtime_ns
    (out/'jobs.jsonl').open('ab').write(b'{"id": "Qu')  # a run stopped while writing
    second=dict(job,id='Quai2')
    assert batch.run(app,[job,second],out,False,resume=True)==0
    lines=(out/'jobs.jsonl').read_text('utf-8').splitlines()
    assert sum('"state": "reused"' in line for line in lines)==1 and (dest/'report.json').stat().st_mtime_ns==stamp
    assert (out/'Quai2/report.json').is_file()
    recipe=json.loads((dest/'recipe.json').read_text('utf-8'))
    assert batch.run(app,recipe,root/'replay',False)==0
    print('PASS resume keeps the complete output, makes the missing one, and the recipe replays')
    for change,word in ((dict(job,resolution=2048),'recette'),(None,'modifi')):
        if change is None:
            texture=next((dest/'Unreal').glob('*_ORM.png'))
            texture.write_bytes(texture.read_bytes()+b'0')
        assert batch.run(app,[change or job],out,False,resume=True)==1
        last=json.loads((out/'jobs.jsonl').read_text('utf-8').splitlines()[-1])
        assert last['state']=='failed' and word in last['error'],last
    print('PASS another recipe or an altered output is reported, never replaced')


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('build',type=Path)
    parser.add_argument('--vulkan',action='store_true')
    options=parser.parse_args()
    assert math.isclose(float(linear(srgb(np.array(.3)))),.3,rel_tol=1e-6)
    with tempfile.TemporaryDirectory(prefix='sx_atlas_') as temp:
        exercise(options.build.resolve(),Path(temp).resolve(),options.vulkan)
