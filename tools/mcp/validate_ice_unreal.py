"""Unreal 5.7 Python commandlet check for two test_ice_profile.py exports.

Run in a disposable project with ShaderixelLink. SX_ICE_FIXTURES is a JSON list
of two absolute material manifests. Set SX_ICE_REOPEN=1 on the second run.
"""
import json
import os
from pathlib import Path
import unreal as ue

library = ue.EditorAssetLibrary
materials = ue.MaterialEditingLibrary
fixtures = json.loads(os.environ['SX_ICE_FIXTURES'])
assert len(fixtures) == 2
parents = set()
reopen = os.environ.get('SX_ICE_REOPEN') == '1'
for index, filename in enumerate(fixtures):
    src = Path(filename)
    desc = json.loads(src.read_text('utf-8'))
    assert desc['materialOnly'] and desc['maskProfile']['maskProfile'] == 'qanga.ice.v1'
    folder = '/Game/ShaderixelIceQA/Subject' + str(index)
    asset = folder + '/' + desc['material']['asset']
    if not reopen:
        assert not library.does_asset_exist(asset), 'Use a fresh QA project'
        ue.SystemLibrary.execute_console_command(None, 'Shaderixel.Import "' + src.as_posix() + '" ' + folder)
    mi = library.load_asset(asset)
    assert mi, asset
    parent = mi.get_editor_property('parent')
    parents.add(parent.get_path_name())
    assert parent.get_path_name() == desc['material']['expectedParent']
    assert parent.get_editor_property('shading_model') == ue.MaterialShadingModel.MSM_SUBSURFACE
    assert parent.get_editor_property('blend_mode') == ue.BlendMode.BLEND_OPAQUE
    for prop in (ue.MaterialProperty.MP_SUBSURFACE_COLOR, ue.MaterialProperty.MP_OPACITY):
        assert materials.get_material_property_input_node(parent,prop), prop
    tint = materials.get_material_instance_vector_parameter_value(mi,'TransmissionTint')
    for actual, expected in zip((tint.r,tint.g,tint.b),desc['material']['vectors']['TransmissionTint']):
        assert abs(actual-expected) < .001
    for key in ('SpanCm','DepthCm','Scale','ScatterStrength'):
        value = materials.get_material_instance_scalar_parameter_value(mi,key)
        assert abs(value - desc['material']['scalars'][key]) < .001
    for data in desc['textures']:
        key = data['role']
        texture = materials.get_material_instance_texture_parameter_value(mi,key)
        assert texture.get_path_name().startswith(folder+'/'), key
        assert texture.get_editor_property('lod_bias') == data['mipBias']
        assert bool(texture.get_editor_property('srgb')) == data['srgb']
        if key == 'BaseColor':
            assert texture.get_editor_property('compression_settings') == ue.TextureCompressionSettings.TC_BC7
        if key in ('IceMask','ORM'):
            assert texture.get_editor_property('compression_settings') == ue.TextureCompressionSettings.TC_MASKS
    print('SX_ICE_INSTANCE',mi.get_path_name(),desc['maskProfile']['spanCm'])
    if not reopen:
        assert library.save_loaded_asset(parent,False)
        assert library.save_directory(folder,False,True)
assert len(parents)==1
print('SX_ICE_PASS', 'reopened' if reopen else 'imported')
