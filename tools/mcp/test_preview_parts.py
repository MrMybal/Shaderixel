"""The material of a project on other models: scale, slots, neighbours, minified motifs, variants. Nothing opened or changed.

python tools/mcp/test_preview_parts.py <application folder> [--vulkan] [--keep <new folder>]
"""
import argparse
import io
import json
from pathlib import Path
import shutil
import struct
import sys
import tempfile
import time

import numpy as np
from PIL import Image

sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'sdk/examples'))
import paint3d_batch as batch

N=1024


def srgb(x):
    return np.where(x<=.0031308,x*12.92,1.055*np.maximum(x,1e-9)**(1/2.4)-.055)


def linear(x):
    return np.where(x<=.04045,x/12.92,((x+.055)/1.055)**2.4)


def motif(u,v):
    a,b=2*np.pi*u,2*np.pi*v
    return np.stack([.5+.4*np.cos(a),.5+.4*np.sin(a),.5+.4*np.cos(b)],-1)


def quads(path,items):
    """Vertical quads 2 m wide and high, side by side. Each item: material, UV size."""
    chunks,views,accessors,prims=bytearray(),[],[],[]

    def accessor(array,kind,component):
        while len(chunks)%4:
            chunks.append(0)
        data=array.tobytes()
        views.append(dict(buffer=0,byteOffset=len(chunks),byteLength=len(data)))
        chunks.extend(data)
        entry=dict(bufferView=len(views)-1,componentType=component,count=len(array),type=kind)
        if kind=='VEC3':
            entry.update(min=array.min(0).tolist(),max=array.max(0).tolist())
        accessors.append(entry)
        return len(accessors)-1

    for i,(_,size) in enumerate(items):
        x=2*i
        points=np.array([(x,0,0),(x+2,0,0),(x+2,2,0),(x,2,0)],'f4')
        uv=np.array([(0,size),(size,size),(size,0),(0,0)],'f4')
        prims.append(dict(attributes=dict(POSITION=accessor(points,'VEC3',5126),TEXCOORD_0=accessor(uv,'VEC2',5126),
                                          NORMAL=accessor(np.array([(0,0,1)]*4,'f4'),'VEC3',5126)),
                          indices=accessor(np.array([0,1,2,0,2,3],'u2'),'SCALAR',5123),material=i))
    data=io.BytesIO()
    Image.new('RGB',(4,4),(255,255,255)).save(data,'png')
    while len(chunks)%4:
        chunks.append(0)
    views.append(dict(buffer=0,byteOffset=len(chunks),byteLength=len(data.getvalue())))
    chunks.extend(data.getvalue())
    while len(chunks)%4:
        chunks.append(0)
    doc=dict(asset=dict(version='2.0'),scene=0,scenes=[dict(nodes=[0])],nodes=[dict(mesh=0)],meshes=[dict(primitives=prims)],
             materials=[m for m,_ in items],accessors=accessors,bufferViews=views,buffers=[dict(byteLength=len(chunks))],
             images=[dict(bufferView=len(views)-1,mimeType='image/png')],textures=[dict(source=0)],
             extensionsUsed=['KHR_texture_transform'])
    text=json.dumps(doc).encode()
    text+=b' '*(-len(text)%4)
    path.write_bytes(struct.pack('<4sII',b'glTF',2,28+len(text)+len(chunks))+struct.pack('<I4s',len(text),b'JSON')+text+
                     struct.pack('<I4s',len(chunks),b'BIN\0')+chunks)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build',type=Path)
    parser.add_argument('--vulkan',action='store_true')
    parser.add_argument('--keep',type=Path)
    args=parser.parse_args()
    root=Path(tempfile.mkdtemp(prefix='sx_parts_'))
    worker=None
    try:
        c=(np.arange(N)+.5)/N
        Image.fromarray(np.uint8(np.round(srgb(motif(*np.meshgrid(c,c)))*255))).save(root/'motif.png')
        # One texel black, one white: the worst case for a view without mipmaps.
        checker=np.indices((N,N)).sum(0)%2*255
        Image.fromarray(np.uint8(np.stack([checker]*3,-1))).save(root/'checker.png')
        own=dict(name='Verre',pbrMetallicRoughness=dict(baseColorFactor=[.1,.3,.7,1],metallicFactor=0,roughnessFactor=.4))
        tiled=dict(name='Beton',pbrMetallicRoughness=dict(baseColorTexture=dict(index=0,extensions=dict(
            KHR_texture_transform=dict(scale=[4,4],offset=[.25,.5]))),metallicFactor=0))
        quads(root/'mur.glb',[(tiled,1),(own,1)])
        quads(root/'plain.glb',[(own,1)])

        worker=batch.Worker(args.build.resolve(),Path(tempfile.mkdtemp(dir=root)),vulkan=args.vulkan)
        worker.deadline=time.monotonic()+100
        while not worker.descriptor.is_file():
            assert worker.process.poll() is None and time.monotonic()<worker.deadline
            time.sleep(.1)
        call=worker.invoke

        def render(name='sheet',**params):
            r=call('paint3d.preview_parts',**params)
            file=root/(name+'.png')
            file.unlink(missing_ok=True)
            worker.invoke('download',uri=r['reference']['uri'],file=file)
            image=np.asarray(Image.open(file).convert('RGB'),float)/255
            assert image.shape==(r['height'],r['width'],3)
            if args.keep:
                args.keep.mkdir(parents=True,exist_ok=True)
                shutil.copy(file,args.keep/file.name)
            return image,r['settings']

        def refused(text,**params):
            try:
                call('paint3d.preview_parts',**params)
            except RuntimeError as error:
                assert text in str(error),error
            else:
                raise AssertionError('accepted: '+text)

        def project(name,image):
            call('paint3d.new',mesh='plane',name=name,resolution=1024)
            call('paint3d.import_maps',baseColor=str(root/image))
            return call('paint3d.info')

        front=[dict(yaw=0,pitch=0,ortho=True,distance=2,target=[0,0,0],fov=.6)]
        info=project('Motif','motif.png')
        before=call('document.list')

        def positions(settings,index=0):
            """World meters of each pixel of a cell, from the reported camera only."""
            cell=settings['cells'][index]
            size=settings['parts'][0]['sizeMeters']
            radius=np.linalg.norm(size)/2
            half=cell['camera']['distance']*np.tan(cell['camera']['fov']/2)*radius
            w,h=cell['width'],cell['height']
            x=((np.arange(w)+.5)/w*2-1)*half*w/h
            y=(1-(np.arange(h)+.5)/h*2)*half
            return np.meshgrid(x+size[0]/2,y+size[1]/2)

        def error(image,x,y,uv,left,right):
            inside=(x>left+.03)&(x<right-.03)&(y>.03)&(y<1.97)
            assert inside.sum()>5000
            return np.abs(linear(image)-motif(*uv(x,2-y)))[inside]

        common=dict(views=front,viewChannel=1,width=800,height=600)
        # 1. The repeat of the model's own material, including its offset. The neighbour keeps its color.
        image,s=render(parts=[dict(path=str(root/'mur.glb'),slots=['Beton'])],**common)
        x,y=positions(s)
        rows={m['slot']:m for m in s['parts'][0]['materials']}
        assert abs(rows['Beton']['metersPerRepeat']-.5)<1e-4 and rows['Beton']['tested'] and not rows['Verre']['tested'],rows
        # The front view looks along the axis of the file: find which way X goes from the picture itself.
        straight=error(image,x,y,lambda a,b:(a*2+.25,b*2+.5),0,2)
        flipped=error(image,4-x,y,lambda a,b:(a*2+.25,b*2+.5),0,2)
        mirror=flipped.mean()<straight.mean()
        best=flipped if mirror else straight
        assert best.mean()<.01 and np.percentile(best,99)<.03,(straight.mean(),flipped.mean())
        if mirror:
            x=4-x
        glass=(x>2.05)&(x<3.95)&(y>.05)&(y<1.95)
        assert np.abs(linear(image)[glass]-[.1,.3,.7]).max()<.01
        print('PASS scale and offset of the material, neighbour kept',round(float(best.mean()),4))

        # 2. A real size, the same on every slot.
        image,s=render(parts=[dict(path=str(root/'mur.glb'),period=.8)],**common)
        x,y=positions(s)
        x=4-x if mirror else x
        assert all(abs(m['metersPerRepeat']-.8)<1e-4 for m in s['parts'][0]['materials'])
        assert error(image,x,y,lambda a,b:((a-2)/.8,b/.8),2,4).mean()<.01
        # The raw UVs of the mesh, then hidden and neutral neighbours.
        image,s=render(parts=[dict(path=str(root/'mur.glb'),slots=[0],uv='mesh',others='hidden')],**common)
        assert error(image,x,y,lambda a,b:(a/2,b/2),0,2).mean()<.01
        assert np.ptp(image[glass],0).max()<.01 and np.abs(linear(image)[glass]-[.1,.3,.7]).max()>.05
        image,_=render(parts=[dict(path=str(root/'mur.glb'),slots=[0],others='neutral')],**common)
        assert np.abs(linear(image)[glass]-[.2,.2,.2]).max()<.02
        print('PASS real size, raw UVs, hidden and neutral neighbours')

        # 3. Another project at the same camera, and a motif far below one pixel.
        call('document.save',path=str(root/'motif.sx3d'))
        project('Damier','checker.png')  # a batch worker closes the previous project
        other=call('paint3d.info')['document']
        call('document.open',path=str(root/'motif.sx3d'))
        for _ in range(100):
            info=call('paint3d.info')
            if info['document']!=other:
                break
            time.sleep(.1)
        assert info['document']!=other
        far=dict(path=str(root/'plain.glb'),repeat=40)
        image,s=render('variants',parts=[far,dict(path=str(root/'plain.glb'))],documents=[info['document'],other],
                       views=front,viewChannel=1,width=300,height=300)
        assert (s['columns'],s['rows'],len(s['cells']))==(2,2,4) and s['cells'][0]['camera']==s['cells'][1]['camera']
        cell=s['cells'][1]
        centre=linear(image)[cell['y']+90:cell['y']+210,cell['x']+90:cell['x']+210]
        assert centre.std()<.01 and abs(centre.mean()-.5)<.02,(centre.std(),centre.mean())
        print('PASS two projects, minified motif stays even',round(float(centre.std()),5))

        # 4. Data channels average the painted value.
        call('paint3d.new',mesh='plane',name='Rugosite',resolution=1024)
        call('paint3d.import_maps',baseColor=str(root/'motif.png'),roughness=str(root/'checker.png'))
        image,s=render(parts=[far],views=front,viewChannel=2,width=300,height=300)
        assert abs(image[90:210,90:210].mean()-.5)<.02,image[90:210,90:210].mean()
        lit,_=render('lit',parts=[dict(path=str(root/'mur.glb'),slots=['Beton'])],width=800,height=600)
        assert lit.std()>.05
        print('PASS painted roughness averaged')

        # A material asked for right after its creation: never its placeholder.
        call('paint3d.new',mesh='plane',name='Bois',resolution=1024,basePreset=3)
        shot=call('paint3d.preview',width=300,height=300,viewChannel=1,yaw=0,pitch=1.5)
        worker.invoke('download',uri=shot['reference']['uri'],file=root/'wood.png')
        wood=np.asarray(Image.open(root/'wood.png').convert('RGB'),float)[140:160,140:160].mean((0,1))
        image,_=render('parts',parts=[dict(path=str(root/'plain.glb'))],views=front,viewChannel=1,width=300,height=300)
        part=image[90:210,90:210].mean((0,1))*255
        assert wood[0]>wood[2]+30 and np.abs(part-wood).max()<25,(wood,part)
        print('PASS wood right after its creation',np.round(wood),np.round(part))

        # A change of the material alone, without any painted pixel, reaches the reduced copies too.
        close=dict(parts=[dict(path=str(root/'plain.glb'),repeat=40)],views=front,viewChannel=1,width=300,height=300)
        seen=[]
        red=call('paint3d.material',action='fill',name='Rouge',baseColor=[.8,.1,.1])['id']
        seen.append(render(**close,showWindow=True)[0][150,150])
        call('paint3d.material',action='update',id=red,visible=False)
        seen.append(render(**close)[0][150,150])
        call('paint3d.material',action='update',id=red,visible=True)
        seen.append(render(**close)[0][150,150])
        assert np.abs(seen[0]-[.8,.1,.1]).max()<.03 and np.abs(seen[1]*255-wood).max()<25 and np.abs(seen[0]-seen[2]).max()<.01,seen
        print('PASS material edits, window open')

        # 5. Refusals, and the projects as they were.
        refused('Matériau absent',parts=[dict(path=str(root/'mur.glb'),slots=['Acier'])])
        refused('Modèle absent',parts=[dict(path=str(root/'nope.glb'))])
        refused('maximum 4096',parts=[dict(path=str(root/'plain.glb'))]*8,width=2048,height=2048)
        refused('introuvable',parts=[dict(path=str(root/'plain.glb'))],documents=[999999])
        assert call('document.list')
        assert call('paint3d.info')['mesh'].lower()!='mur' and before
        print('PASS refusals, project untouched')
    finally:
        if worker:
            worker.close()
        shutil.rmtree(root,ignore_errors=True)


if __name__=='__main__':
    main()
