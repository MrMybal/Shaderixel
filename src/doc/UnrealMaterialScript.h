#pragma once
#include "core/Json.h"
#include <stdexcept>
// Self-contained Editor Python emitted by ExportEffectGraphToUnreal.
// Keep the transfer-only script independent of material graph construction.
namespace sx {

inline constexpr char kUnrealAssets[] = R"PY(
assets = unreal.EditorAssetLibrary
tools = unreal.AssetToolsHelpers.get_asset_tools()
mel = unreal.MaterialEditingLibrary


def lookup(path, cls):
    if not assets.does_asset_exist(path):
        return None
    obj = assets.load_asset(path)
    if not isinstance(obj, cls):
        raise RuntimeError('Expected ' + cls.__name__ + ' at ' + path)
    return obj


def save(obj):
    if not assets.save_loaded_asset(obj, only_if_is_dirty=False):
        raise RuntimeError('Cannot save ' + obj.get_path_name())


parent_path = folder + '/' + parent_name
parent = lookup(parent_path, unreal.Material)
if instance_name:
    instance = lookup(folder + '/' + instance_name, unreal.MaterialInstanceConstant)
    if instance and (not parent or instance.get_editor_property('parent') != parent):
        raise RuntimeError('Refusing to reparent ' + instance.get_path_name())

)PY";

inline constexpr char kUnrealNodes[] = R"PY(
import hashlib
import json

lit = spec['mode'] != 'translucent'
coating = spec['mode'] == 'coating'
# Bump the schema when the generated node topology changes.
signature = hashlib.sha256(json.dumps([1, spec], sort_keys=True).encode()).hexdigest()
tag = 'Shaderixel.EffectGraph'


def texture(path, role):
    defaults = {'normal': '/Engine/EngineMaterials/DefaultNormal',
                'mask': '/Engine/EngineMaterials/DefaultDiffuse_TC_Masks',
                'color': '/Engine/EngineResources/WhiteSquareTexture'}
    path = path or defaults[role]
    # Engine defaults may not be indexed yet when a commandlet starts.
    tex = unreal.load_asset(path)
    if not isinstance(tex, unreal.Texture2D):
        raise RuntimeError('Expected a shared Texture2D at ' + path)
    tc = unreal.TextureCompressionSettings
    st = unreal.MaterialSamplerType
    compression = tex.get_editor_property('compression_settings')
    srgb = tex.get_editor_property('srgb')
    if role == 'normal':
        if srgb or compression != tc.TC_NORMALMAP:
            raise RuntimeError('Expected a linear Normalmap at ' + path)
        sampler = st.SAMPLERTYPE_NORMAL
    elif role == 'mask':
        if srgb or compression != tc.TC_MASKS:
            raise RuntimeError('Expected a linear Masks texture at ' + path)
        if any(tex.get_editor_property(axis) != unreal.TextureAddress.TA_WRAP for axis in ('address_x', 'address_y')):
            raise RuntimeError('Expected Wrap on both axes at ' + path)
        sampler = st.SAMPLERTYPE_MASKS
    elif compression == tc.TC_MASKS and not srgb:
        sampler = st.SAMPLERTYPE_MASKS
    elif compression == tc.TC_DEFAULT:
        sampler = st.SAMPLERTYPE_COLOR if srgb else st.SAMPLERTYPE_LINEAR_COLOR
    else:
        raise RuntimeError('Expected Default or linear Masks compression at ' + path)
    return dict(texture=tex, sampler_type=sampler)


def node(kind, **props):
    obj = mel.create_material_expression(parent, getattr(unreal, 'MaterialExpression' + kind), 0, 0)
    if not obj:
        raise RuntimeError('Cannot create ' + kind)
    for k, v in props.items():
        obj.set_editor_property(k, v)
    return obj


def link(src, dst, pin='', output=''):
    if not mel.connect_material_expressions(src, output, dst, pin):
        raise RuntimeError('Cannot connect ' + src.get_name() + ' to ' + dst.get_name() + '.' + pin)


def bind(src, prop):
    if not mel.connect_material_property(src, '', prop):
        raise RuntimeError('Cannot connect ' + str(prop))


def mask(src, channels):
    out = node('ComponentMask', **{c: c in channels for c in 'rgba'})
    link(src, out)
    return out


def scalar(name, value, low=0, high=1, group='Surface'):
    return node('ScalarParameter', parameter_name=name, default_value=float(value),
                slider_min=float(low), slider_max=float(high), group=group)


def vector(name, value, group='Palette'):
    return node('VectorParameter', parameter_name=name, default_value=unreal.LinearColor(*value), group=group)


def binary(kind, a, b):
    out = node(kind)
    link(a, out, 'A')
    link(b, out, 'B')
    return out


def mul(a, b):
    return binary('Multiply', a, b)


def mix(a, b, weight):
    out = binary('LinearInterpolate', a, b)
    link(weight, out, 'Alpha')
    return out


)PY";

inline constexpr char kUnrealBuildMaterial[] = R"PY(
def graph(uv, shared):
    size = vector('ImageSize', [spec['width'], spec['height'], 0, 0], 'Shaderixel')
    pins = {'UV': uv, 'Size': mask(size, 'rg')}
    for key, t in spec['textures'].items():
        pins[key] = node('TextureObjectParameter', parameter_name=t['name'], group='Textures', **shared[key])
    for p in spec['params']:
        if p['size'] == 1:
            expr = scalar(p['name'], p['default'], p['min'], p['max'], 'Shaderixel')
        else:
            expr = vector(p['name'], p['default'], 'Shaderixel')
            if p['size'] == 2:
                expr = mask(expr, 'rg')
            elif p['size'] == 4:
                rgba = node('AppendVector')
                link(expr, rgba, 'A')
                link(expr, rgba, 'B', 'A')
                expr = rgba
        pins[p['id']] = expr
    inputs = []
    for key in pins:
        pin = unreal.CustomInput()
        pin.set_editor_property('input_name', key)
        inputs.append(pin)
    custom = node('Custom', description='Shaderixel ' + parent_name, code=spec['code'],
                  output_type=unreal.CustomMaterialOutputType.CMOT_FLOAT4, inputs=inputs)
    for key, expr in pins.items():
        link(expr, custom, key)
    return custom


def surface(result, uv, normal):
    prop = unreal.MaterialProperty
    metal = scalar('Metallic', 0.14 if coating else 0)
    rough = scalar('Roughness', 0.48 if coating else 0.5)
    ao = scalar('AmbientOcclusion', 1)
    if coating:
        wear, dust, grain = (mask(result, c) for c in 'rgb')
        vertex = mask(node('VertexColor'), 'r')
        wear = mul(wear, mix(node('Constant', r=1.0), vertex, scalar('VertexWear', 0)))
        paint = vector('Paint', [0.41, 0.37, 0.31, 1])
        alloy = vector('Alloy', [0.31, 0.28, 0.234, 1])
        oxide = vector('Oxide', [0.115, 0.05, 0.024, 1])
        color = mix(mix(paint, alloy, wear), oxide, dust)
        color = mul(color, mix(node('Constant', r=0.62), node('Constant', r=1.38), grain))
        metal = mix(mix(metal, scalar('ExposedMetal', 0.92), wear), node('Constant', r=0.021), dust)
        rough = mix(mix(rough, scalar('Polish', 0.32), wear), scalar('DustRoughness', 0.87), dust)
        variation = mul(binary('Subtract', grain, node('Constant', r=0.5)), scalar('RoughnessVariation', 0.28))
        adjusted = node('Saturate')
        link(binary('Add', rough, variation), adjusted)
        rough = adjusted
        ao = mul(ao, mix(node('Constant', r=1.0), node('Constant', r=0.78), dust))
    else:
        paint = color = mask(result, 'rgb')
    detail = node('TextureSampleParameter2D', parameter_name='DetailNormal', group='Textures', **normal)
    link(mul(uv, scalar('DetailTile', 1.8 if coating else 1, high=12)), detail, 'UVs')
    flat = node('Constant3Vector', constant=unreal.LinearColor(0, 0, 1, 1))
    unit = node('Normalize')
    link(mix(flat, detail, scalar('NormalStrength', 0.71 if coating else 1, high=3)), unit)
    bind(color, prop.MP_BASE_COLOR)
    bind(metal, prop.MP_METALLIC)
    bind(rough, prop.MP_ROUGHNESS)
    bind(ao, prop.MP_AMBIENT_OCCLUSION)
    bind(unit, prop.MP_NORMAL)
    bind(mul(paint, scalar('Glow', 0, high=12)), prop.MP_EMISSIVE_COLOR)


if parent:
    if assets.get_metadata_tag(parent, tag) != signature:
        raise RuntimeError('Different parent at ' + parent_path + '. Use a new name or transfer values only.')
else:
    shared = {k: texture(t['path'], 'mask' if coating else 'color') for k, t in spec['textures'].items()}
    normal = texture(spec['normal'], 'normal') if lit else None
    parent = tools.create_asset(parent_name, folder, unreal.Material, unreal.MaterialFactoryNew())
    if not parent:
        raise RuntimeError('Cannot create ' + parent_path)
    shading = unreal.MaterialShadingModel
    blend = unreal.BlendMode
    parent.set_editor_property('shading_model', shading.MSM_DEFAULT_LIT if lit else shading.MSM_UNLIT)
    parent.set_editor_property('blend_mode', blend.BLEND_OPAQUE if lit else blend.BLEND_TRANSLUCENT)
    uv = node('TextureCoordinate')
    result = graph(uv, shared)
    if lit:
        surface(result, uv, normal)
        # MeshShade meshes may already use Nanite on first assignment.
        mel.set_material_usage(parent, unreal.MaterialUsage.MATUSAGE_NANITE)
    else:
        bind(mask(result, 'rgb'), unreal.MaterialProperty.MP_EMISSIVE_COLOR)
        bind(mask(result, 'a'), unreal.MaterialProperty.MP_OPACITY)
    mel.layout_material_expressions(parent)
    mel.recompile_material(parent)
    assets.set_metadata_tag(parent, tag, signature)
    save(parent)

)PY";

inline constexpr char kUnrealUpdateInstance[] = R"PY(
import math

if (parent.get_editor_property('blend_mode') != unreal.BlendMode.BLEND_OPAQUE or
        parent.get_editor_property('shading_model') != unreal.MaterialShadingModel.MSM_DEFAULT_LIT):
    raise RuntimeError('Expected an opaque Default Lit parent at ' + parent_path)

# Validate the complete transfer before writing the first override.
scalars = {str(k).casefold() for k in mel.get_scalar_parameter_names(parent)}
vectors = {str(k).casefold() for k in mel.get_vector_parameter_names(parent)}
for key, value in values.items():
    if key.casefold() not in (vectors if isinstance(value, list) else scalars):
        raise RuntimeError('Missing or incompatible parameter ' + key + ' on ' + parent_path)
if not instance:
    instance = tools.create_asset(instance_name, folder, unreal.MaterialInstanceConstant,
                                  unreal.MaterialInstanceConstantFactoryNew())
    if not instance:
        raise RuntimeError('Cannot create ' + instance_name)
    mel.set_material_instance_parent(instance, parent)
for key, value in values.items():
    if isinstance(value, list):
        mel.set_material_instance_vector_parameter_value(instance, key, unreal.LinearColor(*value))
    else:
        mel.set_material_instance_scalar_parameter_value(instance, key, float(value))
mel.update_material_instance(instance)
# UE 5.5 setters return False even on success. Check the effective values.
for key, value in values.items():
    if isinstance(value, list):
        color = mel.get_material_instance_vector_parameter_value(instance, key)
        pairs = zip(value, (color.r, color.g, color.b, color.a))
    else:
        pairs = [(value, mel.get_material_instance_scalar_parameter_value(instance, key))]
    if not all(math.isclose(a, b, rel_tol=1e-6, abs_tol=1e-6) for a, b in pairs):
        raise RuntimeError('Cannot verify ' + key)
save(instance)

)PY";

inline constexpr char kUnrealSkin[] = R"PY(
import os

realistic = spec['mode'] == 'skin_sss_wrinkles'
roles = dict(Albedo='color', Normal='normal', ORM='mask', SSS='mask')
if realistic:
    roles.update(CompressionNormal='normal', StretchNormal='normal',
                 CompressionCR='mask', StretchCR='mask', Regions0='mask', Regions1='mask')


# A second export must never silently use the first character's textures.
sources = {}
if spec['import_png']:
    for key in roles:
        filename = os.path.join(os.path.dirname(os.path.abspath(__file__)), '1001_Head', key + '.png')
        digest = hashlib.sha256()
        with open(filename, 'rb') as stream:
            for chunk in iter(lambda: stream.read(1024 * 1024), b''):
                digest.update(chunk)
        sources[key] = (filename, digest.hexdigest())
    signature = hashlib.sha256((signature + ''.join(v[1] for v in sources.values())).encode()).hexdigest()


def load_map(key, role):
    name = 'T_Head_' + key
    path = folder + '/' + name
    tex = lookup(path, unreal.Texture2D)
    if tex and sources and assets.get_metadata_tag(tex, tag) != sources[key][1]:
        raise RuntimeError('Choose a new Unreal folder. Different source at ' + path)
    if not tex and spec['import_png']:
        task = unreal.AssetImportTask()
        filename = sources[key][0]
        for k, v in dict(filename=filename, destination_name=name, destination_path=folder,
                         automated=True, replace_existing=False, save=False).items():
            task.set_editor_property(k, v)
        tools.import_asset_tasks([task])
        tex = lookup(path, unreal.Texture2D)
        if not tex:
            raise RuntimeError('Cannot import ' + filename)
        tc = unreal.TextureCompressionSettings
        tex.set_editor_property('compression_settings', dict(color=tc.TC_DEFAULT, normal=tc.TC_NORMALMAP,
                                                            mask=tc.TC_MASKS)[role])
        tex.set_editor_property('srgb', role == 'color')
        assets.set_metadata_tag(tex, tag, sources[key][1])
        save(tex)
    if not tex or tex.get_editor_property('srgb') != (role == 'color'):
        raise RuntimeError('Missing texture or incorrect color space at ' + path)
    return texture(path, role)


def clamp01(expr):
    out = node('Saturate')
    link(expr, out)
    return out


def weight(samples, stretch):
    total = node('Constant', r=0.0)
    for binding in spec['regions']:
        tex = samples[binding['map']]
        channel = binding['channel']
        if channel == 'a':
            region = node('Multiply', const_b=1.0)
            link(tex, region, 'A', 'A')
        else:
            region = mask(tex, channel)
        curve = curves[binding['parameter']]
        if stretch:
            curve = mul(curve, node('Constant', r=-1.0))
        total = binary('Add', total, mul(region, clamp01(curve)))
    return clamp01(total)


def skin(samples):
    prop = unreal.MaterialProperty
    orm = samples['ORM']
    ao, roughness, metallic = (mask(orm, c) for c in 'rgb')
    color, normal = samples['Albedo'], samples['Normal']
    thickness = mask(samples['SSS'], 'r')
    if realistic:
        bind(mul(thickness, scalar('SSS_Strength', 1)), prop.MP_OPACITY)
        flat = node('Constant3Vector', constant=unreal.LinearColor(0, 0, 1, 1))
        for mode in ('Compression', 'Stretch'):
            alpha = weight(samples, mode == 'Stretch')
            delta = binary('Subtract', samples[mode + 'Normal'], flat)
            normal = binary('Add', normal, mul(delta, alpha))
            cr = samples[mode + 'CR']
            ao = mul(ao, mix(node('Constant', r=1.0), mask(cr, 'r'), alpha))
            bias = binary('Subtract', mask(cr, 'g'), node('Constant', r=0.5))
            roughness = binary('Add', roughness, mul(bias, alpha))
    else:
        tint = vector('WarmTint', [1.0, 0.81, 0.74, 1.0])
        color = mix(color, mul(color, mask(tint, 'rgb')), mul(thickness, scalar('Warmth', 0.25)))
        roughness = mix(roughness, scalar('SoftRoughness', 0.68), scalar('SpecularSoftness', 0.5))
    unit = node('Normalize')
    link(normal, unit)
    bind(unit, prop.MP_NORMAL)
    bind(color, prop.MP_BASE_COLOR)
    bind(metallic, prop.MP_METALLIC)
    bind(clamp01(roughness), prop.MP_ROUGHNESS)
    bind(ao, prop.MP_AMBIENT_OCCLUSION)


if parent:
    if assets.get_metadata_tag(parent, tag) != signature:
        raise RuntimeError('Incompatible material at ' + parent_path)
else:
    shared = {k: load_map(k, role) for k, role in roles.items()}
    profile = None
    if realistic and spec['profile']:
        profile = lookup(spec['profile'], unreal.SubsurfaceProfile)
        if not profile:
            raise RuntimeError('Missing Subsurface Profile ' + spec['profile'])
    parent = tools.create_asset(parent_name, folder, unreal.Material, unreal.MaterialFactoryNew())
    if not parent:
        raise RuntimeError('Cannot create ' + parent_path)
    shading = unreal.MaterialShadingModel
    parent.set_editor_property('blend_mode', unreal.BlendMode.BLEND_OPAQUE)
    parent.set_editor_property('shading_model', shading.MSM_SUBSURFACE_PROFILE if realistic else shading.MSM_DEFAULT_LIT)
    if profile:
        parent.set_editor_property('subsurface_profile', profile)
    samples = {k: node('TextureSampleParameter2D', parameter_name=k, group='Textures', **params)
               for k, params in shared.items()}
    if realistic:
        curves = {r['parameter']: scalar(r['parameter'], 0, -1, 1, 'Wrinkles') for r in spec['regions']}
    skin(samples)
    mel.set_material_usage(parent, unreal.MaterialUsage.MATUSAGE_SKELETAL_MESH)
    mel.layout_material_expressions(parent)
    mel.recompile_material(parent)
    assets.set_metadata_tag(parent, tag, signature)
    save(parent)
if not instance:
    instance = tools.create_asset(instance_name, folder, unreal.MaterialInstanceConstant,
                                  unreal.MaterialInstanceConstantFactoryNew())
    if not instance:
        raise RuntimeError('Cannot create ' + instance_name)
    mel.set_material_instance_parent(instance, parent)
    mel.update_material_instance(instance)
    save(instance)
unreal.log('Shaderixel skin material ' + instance.get_path_name())
)PY";

inline Json WrinkleBindings(bool dna = false) {
    Json bindings = Json::Array();
    const char* names[] = {"Forehead","Glabella","CrowFeet_L","CrowFeet_R","Nasolabial_L","Nasolabial_R","Neck","Lips"};
    if (dna) std::swap(names[6],names[7]);
    for (int i=0; i<8; ++i) {
        Json r;
        r["region"]=names[i];
        r["index"]=i;
        r["parameter"]=std::string("Wrinkle_")+names[i];
        r["map"]=i<4?"Regions0":dna?"CyDNARegions1":"Regions1";
        r["channel"]=std::string(1,"rgba"[i%4]);
        bindings.Push(r);
    }
    return bindings;
}

inline std::string SkinMaterialScript(const std::string& mode,const std::string& folder,
                                     const std::string& parent,const std::string& instance,
                                     const std::string& profile,bool importPng) {
    if ((folder!="/Game" && !folder.starts_with("/Game/")) || folder.ends_with('/') ||
        folder.find("//")!=std::string::npos ||
        folder.find_first_not_of("/abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")!=std::string::npos)
        throw std::invalid_argument("Invalid Unreal folder");
    Json spec;
    spec["mode"]=mode;
    spec["regions"]=WrinkleBindings();
    spec["profile"]=profile;
    spec["import_png"]=int(importPng);
    std::string py="# Shaderixel skin material, run in Unreal Editor\nimport unreal\n";
    py += "folder = "+Json(folder).Dump()+"\nparent_name = "+Json(parent).Dump()+"\n";
    py += "instance_name = "+Json(instance).Dump()+"\nspec = "+spec.Dump(2)+"\n";
    return py+kUnrealAssets+kUnrealNodes+kUnrealSkin;
}

}  // namespace sx
