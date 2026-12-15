"""Run in the Unreal Python commandlet, twice, inside an isolated QA project.
Set SX_BATCH to the batch output directory. Set SX_VERIFY_REOPEN=1 for pass 2.
"""
import hashlib
import json
import os
from pathlib import Path
import unreal as ue


def require(condition,reason):
    if not condition:
        raise RuntimeError(reason)


def verify(root,reopen):
    library=ue.EditorAssetLibrary
    materials=ue.MaterialEditingLibrary
    shared={}
    assets=[]
    manifests=sorted(root.glob('*/Unreal/*.sxmat.json'))
    require(manifests,'No Unreal manifests found')
    for src in manifests:
        name=src.parent.parent.name
        desc=json.loads(src.read_text('utf-8'))
        config=desc['material']
        folder='/Game/ShaderixelBatchQA/'+name
        asset=folder+'/'+config['asset']
        if not reopen:
            require(not library.does_asset_exist(asset),'Use an empty QA folder for '+asset)
            ue.SystemLibrary.execute_console_command(None,'Shaderixel.Import "'+src.as_posix()+'" '+folder)
        instance=library.load_asset(asset)
        require(instance,asset)
        parent=instance.get_editor_property('parent')
        require(parent.get_path_name()==config['expectedParent'],str(parent))
        require(parent.get_editor_property('blend_mode')==ue.BlendMode.BLEND_OPAQUE,asset+' blend')
        if config.get('shadingModel') in ('Subsurface','ClearCoat'):
            sss=config['shadingModel']=='Subsurface'
            model=ue.MaterialShadingModel.MSM_SUBSURFACE if sss else ue.MaterialShadingModel.MSM_CLEAR_COAT
            require(parent.get_editor_property('shading_model')==model,asset+' model')
        for prop in ('MP_BASE_COLOR','MP_NORMAL','MP_ROUGHNESS','MP_AMBIENT_OCCLUSION'):
            require(materials.get_material_property_input_node(parent,getattr(ue.MaterialProperty,prop)),asset+' '+prop)
        actual={}
        for key,value in config.get('scalars',{}).items():
            current=materials.get_material_instance_scalar_parameter_value(instance,key)
            require(abs(current-value)<.0001*max(1,abs(value)),f'{asset} {key} {current} != {value}')
            actual[key]=current
        for key,rgb in config.get('vectors',{}).items():
            current=materials.get_material_instance_vector_parameter_value(instance,key)
            require(all(abs(a-b)<.001 for a,b in zip(rgb,(current.r,current.g,current.b))),key)
        paths={}
        for item in desc['textures']:
            key=item['parameter']
            tex=materials.get_material_instance_texture_parameter_value(instance,key)
            require(tex,asset+' '+key)
            path=tex.get_path_name()
            paths[key]=path
            if item.get('shared'):
                data=(src.parent/item['file']).read_bytes()
                signature=(hashlib.sha256(data).hexdigest(),item['role'],item['srgb'],item['compression'],
                           item.get('mipBias',0),item.get('maxSize',0))
                require(path.startswith('/Game/Shaderixel/Shared/') and shared.setdefault(signature,path)==path,path)
            else:
                require(path.startswith(folder+'/'),path)
            require(tex.get_editor_property('srgb')==item['srgb'],path+' sRGB')
            compression={'Default':'TC_DEFAULT','BC7':'TC_BC7','Masks':'TC_MASKS','Normalmap':'TC_NORMALMAP'}
            require(tex.get_editor_property('compression_settings')==getattr(ue.TextureCompressionSettings,compression[item['compression']]),path+' compression')
            for field,prop in [('mipBias','lod_bias'),('maxSize','max_texture_size')]:
                if field in item:
                    require(tex.get_editor_property(prop)==item[field],path+' '+prop)
            if not reopen:
                require(library.save_loaded_asset(tex,False),path)
        if not reopen:
            require(library.save_loaded_asset(parent,False),asset+' parent')
            require(library.save_loaded_asset(instance,False),asset)
        assets.append(dict(asset=asset,parent=parent.get_path_name(),textures=paths,scalars=actual))
        print('SX_VALIDATED',asset)
    return dict(reopened=reopen,uniqueSharedTextures=len(shared),instances=assets)


root=Path(os.environ['SX_BATCH']).resolve(strict=True)
reopen=os.environ.get('SX_VERIFY_REOPEN')=='1'
target=root/('unreal-reopened.json' if reopen else 'unreal-imported.json')
result=verify(root,reopen)
target.write_text(json.dumps(result,indent=2),encoding='utf-8')
print('SX_BATCH_PASS',len(result['instances']),result['uniqueSharedTextures'])
