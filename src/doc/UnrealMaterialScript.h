#pragma once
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

inline constexpr char kUnrealBuildMaterial[] = R"PY(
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

}  // namespace sx
