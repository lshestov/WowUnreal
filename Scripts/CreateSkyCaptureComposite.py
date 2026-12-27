"""Run in a staging copy with UE 5.7 Python Editor scripting enabled."""

import unreal

DIRECTORY = '/Game/Materials'
NAME = 'M_WowSkyCaptureComposite'
PATH = f'{DIRECTORY}/{NAME}'
EDIT = unreal.MaterialEditingLibrary


def link(source, output, target, slot):
    if not EDIT.connect_material_expressions(source, output, target, slot):
        raise RuntimeError(f'{source.get_class().get_name()}.{output} -> {slot}')


if unreal.EditorAssetLibrary.does_asset_exist(PATH):
    raise RuntimeError(f'{PATH} already exists. Use a fresh staging copy.')
placeholder = unreal.load_asset('/Engine/EngineResources/WhiteSquareTexture')
if placeholder is None:
    raise RuntimeError('Missing the existing Engine WhiteSquareTexture compile default')
material = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
    NAME, DIRECTORY, unreal.Material, unreal.MaterialFactoryNew())
if material is None:
    raise RuntimeError(f'Could not create {PATH}')

material.set_editor_property('material_domain', unreal.MaterialDomain.MD_SURFACE)
material.set_editor_property('shading_model', unreal.MaterialShadingModel.MSM_UNLIT)
material.set_editor_property('blend_mode', unreal.BlendMode.BLEND_OPAQUE)
material.set_editor_property('two_sided', True)
material.set_editor_property('is_sky', True)
screen = EDIT.create_material_expression(material, unreal.MaterialExpressionScreenPosition)
source = EDIT.create_material_expression(material, unreal.MaterialExpressionTextureObjectParameter)
source.set_editor_property('parameter_name', 'CapturedLinearSky')
source.set_editor_property('texture', placeholder)
sample = EDIT.create_material_expression(material, unreal.MaterialExpressionCustom)
sample.set_editor_property('output_type', unreal.CustomMaterialOutputType.CMOT_FLOAT3)
# The runtime input is an RGBA16F render target with linear gamma and clamp addressing.
# As in the packaged Glue RT materials, the texture object supplies its own sampler.
sample.set_editor_property('code', 'return Texture2DSample(Source, SourceSampler, UV).rgb;')
inputs = []
for name in ('Source', 'UV'):
    item = unreal.CustomInput()
    item.set_editor_property('input_name', name)
    inputs.append(item)
sample.set_editor_property('inputs', inputs)
link(source, '', sample, 'Source')
link(screen, 'ViewportUV', sample, 'UV')
if not EDIT.connect_material_property(sample, '', unreal.MaterialProperty.MP_EMISSIVE_COLOR):
    raise RuntimeError('Could not connect linear RGB to sky emissive')
EDIT.layout_material_expressions(material)
EDIT.recompile_material(material)
if not unreal.EditorAssetLibrary.save_loaded_asset(material):
    raise RuntimeError(f'Could not save {PATH}')
unreal.log(f'WOW_SKY_CAPTURE_MATERIAL_SAVED {PATH}')
