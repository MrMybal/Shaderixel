"""PBR inspection, trim sheets, decal atlases and paired render comparisons.

All file writes go into a new directory. Requires Pillow. Coordinates in
sheet.json are top-left UVs, measured at the centres of content texels.
"""
import argparse
import json
import math
from pathlib import Path
import tempfile

from PIL import Image, ImageChops, ImageStat


def read_maps(folder):
    folder=Path(folder)
    manifests=list(folder.glob('*.sxmat.json'))
    decals=list(folder.glob('*.sxdecal.json')) or list(folder.glob('*.decal.json'))
    if len(manifests)+len(decals)!=1:
        raise ValueError(f'Expected one material or decal in {folder}')
    manifest=json.loads((manifests or decals)[0].read_text('utf-8-sig'))
    result={}
    if decals:
        if manifest.get('format') not in ('MeshShade.Decal.1','Shaderixel.Decal.1'):
            raise ValueError('Unsupported decal format')
        names=dict(base_color='BaseColor',normal='Normal',height='Height',orm='ORM',emissive='Emissive')
        rows=[dict(role=names[role],file=file) for role,file in manifest['maps'].items() if role in names]
        if 'base_color' not in manifest['maps']:
            raise ValueError('Missing decal base_color')
    else:
        rows=manifest['textures']
    for row in rows:
        path=(folder/row['file']).resolve(strict=True)
        if path.parent!=folder.resolve() or path.suffix.lower()!='.png':
            raise ValueError(f'Invalid texture path {path}')
        if row['role'] in result:
            raise ValueError(f"Duplicate texture role {row['role']}")
        result[row['role']]=path
    return result


def compare(reference, candidate, dest):
    """Report differences, never claim that different lighting is a shader error."""
    with Image.open(reference) as a, Image.open(candidate) as b:
        if a.size!=b.size:
            raise ValueError('Compare renders at matching resolutions')
        diff=ImageChops.difference(a.convert('RGB'),b.convert('RGB'))
    stat=ImageStat.Stat(diff)
    result={'mae':sum(stat.mean)/3,'rmse':math.sqrt(sum(x*x for x in stat.rms)/3),
            'size':diff.size,'reference':str(reference),'candidate':str(candidate)}
    diff.point(lambda x:min(255,x*4)).save(dest/'difference.png')
    return result


def audit_material(folder, seamless=False, maxEdge=12, maxBadNormals=.02):
    textures=read_maps(folder)
    result={'warnings':[],'maps':{},'estimatedMiB':0}
    size=None
    for role,path in textures.items():
        with Image.open(path) as raw:
            if size and size!=raw.size:
                result['warnings'].append(role+': resolution differs')
            size=raw.size
            w,h=size
            # One byte per pixel for BC5/BC7, plus a complete mip chain.
            result['estimatedMiB']+=w*h*4/3/1048576
            im=raw.convert('RGB')
        stat=ImageStat.Stat(im)
        info=dict(size=size,range=im.getextrema(),mean=stat.mean)
        if seamless:
            pairs=[(im.crop((0,0,w,1)),im.crop((0,h-1,w,h))),
                   (im.crop((0,0,1,h)),im.crop((w-1,0,w,h)))]
            info['edgeMAE']=[sum(ImageStat.Stat(ImageChops.difference(a,b)).mean)/3 for a,b in pairs]
            if max(info['edgeMAE'])>maxEdge:
                result['warnings'].append(role+': opposite borders differ')
        if role=='Normal':
            sample=im.copy()
            sample.thumbnail((512,512),Image.Resampling.NEAREST)
            pixels=sample.get_flattened_data() if hasattr(sample,'get_flattened_data') else list(sample.getdata())
            invalid=sum(abs(sum((v/127.5-1)**2 for v in p)-1)>.12 or p[2]<124 for p in pixels)
            info['badNormalFraction']=invalid/len(pixels)
            if info['badNormalFraction']>maxBadNormals:
                result['warnings'].append('Normal: review length and tangent Z')
        if role=='ORM':
            hist=im.getchannel(2).histogram()
            info['intermediateMetalFraction']=sum(hist[26:230])/(w*h)
            if info['intermediateMetalFraction']>.35:
                result['warnings'].append('ORM: review partial metal coverage')
        if role=='BaseColor' and max(stat.stddev)<1:
            result['warnings'].append('BaseColor: uniform albedo')
        result['maps'][role]=info
    for role in ('Normal','BaseColor','ORM'):
        if role not in textures:
            result['warnings'].append(role+': missing')
    return result


def build_sheet(spec, dest):
    mode=spec['mode']
    if mode not in ('trims','decals'):
        raise ValueError('Expected trims or decals')
    tiles=spec['tiles']
    if not 1<=len(tiles)<=128:
        raise ValueError('Expected 1..128 tiles')
    width,height=spec.get('size',[2048,2048])
    pad=spec.get('padding',8)
    if not all(type(x)==int for x in (width,height,pad)) or not (16<=width<=8192 and 16<=height<=8192 and 1<=pad<=128):
        raise ValueError('Invalid sheet dimensions')
    cols=1 if mode=='trims' else math.ceil(math.sqrt(len(tiles)))
    rows=math.ceil(len(tiles)/cols)
    result=dict(mode=mode,size=[width,height],padding=pad,tiles=[],maps={})
    names=set()
    sources=[]
    for i,entry in enumerate(tiles):
        name=entry['id']
        if not isinstance(name,str) or not name or name in names:
            raise ValueError('Expected unique nonempty tile ids')
        names.add(name)
        maps=read_maps(entry['folder']) if 'folder' in entry else entry['maps']
        roles={'BaseColor','Normal','Height','ORM','Emissive','Opacity','IceMask'}
        if not maps or not set(maps)<=roles or (sources and set(maps)!=set(sources[0])):
            raise ValueError('Every tile must contain the same map roles')
        sources.append(maps)
        x,y=i%cols,i//cols
        x0,y0=x*width//cols+pad,y*height//rows+pad
        x1,y1=(x+1)*width//cols-pad,(y+1)*height//rows-pad
        if x1-x0<2 or y1-y0<2:
            raise ValueError('Padding leaves insufficient space')
        result['tiles'].append(dict(id=name,rect=[x0,y0,x1,y1],
            uv=[(x0+.5)/width,(y0+.5)/height,(x1-.5)/width,(y1-.5)/height]))
    for role in sources[0]:
        sheet=Image.new('RGBA',(width,height))
        for item,source in zip(result['tiles'],sources):
            x0,y0,x1,y1=item['rect']
            with Image.open(source[role]) as raw:
                if raw.width>8192 or raw.height>8192:
                    raise ValueError('Source exceeds 8192 pixels')
                tile=raw.convert('RGBA')
                if mode=='trims':
                    repeats=item.setdefault('repeats',max(1,round((x1-x0)*tile.height/((y1-y0)*tile.width))))
                    if repeats>min(256,x1-x0):
                        raise ValueError('Excessive horizontal repetition')
                    # Divide the full width so the last motif is never cut off.
                    strip=Image.new('RGBA',(x1-x0,y1-y0))
                    cache={}
                    for column in range(repeats):
                        start=column*strip.width//repeats
                        pitch=(column+1)*strip.width//repeats-start
                        if pitch not in cache:
                            cache[pitch]=tile.resize((pitch,strip.height),Image.Resampling.LANCZOS)
                        strip.paste(cache[pitch],(start,0))
                    tile=strip
                else:
                    tile=tile.resize((x1-x0,y1-y0),Image.Resampling.LANCZOS)
            sheet.paste(tile,(x0,y0))
            # Extend edge texels and corners, leaving neighbouring islands independent.
            for x,dx in ((0,x0-pad),(tile.width-1,x1)):
                sheet.paste(tile.crop((x,0,x+1,tile.height)).resize((pad,tile.height)),(dx,y0))
            for y,dy in ((y0,y0-pad),(y1-1,y1)):
                edge=sheet.crop((x0-pad,y,x1+pad,y+1))
                sheet.paste(edge.resize((edge.width,pad)),(x0-pad,dy))
        name=role+'.png'
        sheet.save(dest/name)
        result['maps'][role]=name
    return result


def run(spec, output):
    output=output.resolve()
    if output.exists():
        raise FileExistsError(output)
    output.parent.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        stage=Path(tmp)/'new'
        stage.mkdir()
        mode=spec['mode']
        if mode=='compare':
            report=compare(spec['reference'],spec['candidate'],stage)
        elif mode=='audit':
            report=audit_material(spec['folder'],**spec.get('options',{}))
        else:
            report=build_sheet(spec,stage)
        (stage/'sheet.json' if mode in ('trims','decals') else stage/'report.json').write_text(
            json.dumps(report,indent=2,ensure_ascii=False),encoding='utf-8')
        stage.rename(output)
    return report


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('spec',type=Path)
    parser.add_argument('output',type=Path)
    args=parser.parse_args()
    print(json.dumps(run(json.loads(args.spec.read_text('utf-8-sig')),args.output),indent=2))
