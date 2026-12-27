"""Generate the depth fog pass for enclosed world-model views."""
import unreal

edit = unreal.MaterialEditingLibrary
name = 'M_WowIndoorFog'
path = '/Game/Materials/' + name
asset = unreal.load_asset(path) if unreal.EditorAssetLibrary.does_asset_exist(path) else None
if asset is None:
    asset = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
        name, '/Game/Materials', unreal.Material, unreal.MaterialFactoryNew())
edit.delete_all_material_expressions(asset)
asset.set_editor_property('material_domain', unreal.MaterialDomain.MD_POST_PROCESS)
asset.set_editor_property('blendable_location', unreal.BlendableLocation.BL_SCENE_COLOR_BEFORE_BLOOM)


def node(kind):
    return edit.create_material_expression(asset, kind)


def vector(key, default):
    param = node(unreal.MaterialExpressionVectorParameter)
    param.set_editor_property('parameter_name', key)
    param.set_editor_property('default_value', default)
    return param


scene = node(unreal.MaterialExpressionSceneTexture)
scene.set_editor_property('scene_texture_id', unreal.SceneTextureId.PPI_POST_PROCESS_INPUT0)
# This pass runs at output resolution after temporal upsampling. SceneTexture
# maps its default viewport UV to the depth buffer's own view rect.
depth = node(unreal.MaterialExpressionSceneTexture)
depth.set_editor_property('scene_texture_id', unreal.SceneTextureId.PPI_SCENE_DEPTH)
depth.set_editor_property('filtered', False)
fog = node(unreal.MaterialExpressionCustom)
fog.set_editor_property('description', 'MapObj fog in display space')
fog.set_editor_property('output_type', unreal.CustomMaterialOutputType.CMOT_FLOAT3)
pins = [
    ('SceneRGB', scene),
    ('DepthBuffer', depth),
    ('FogRGB', vector('FogRGB', unreal.LinearColor(0, 0, 0, 1))),
    ('FogRange', vector('FogRange', unreal.LinearColor(0, 0, 1, 1))),
]
inputs = []
for key, _ in pins:
    item = unreal.CustomInput()
    item.set_editor_property('input_name', key)
    inputs.append(item)
fog.set_editor_property('inputs', inputs)
fog.set_editor_property('code', """
// SceneTexture:SceneDepth is linear view depth, in the same units as FogRange.
float viewDepth = DepthBuffer.r;
float3 scene = SceneRGB.rgb;
float width = FogRange.y - FogRange.x;
if (width <= 0.0 || viewDepth <= FogRange.x || viewDepth >= 810000.0) return scene;
float vis = pow(saturate((FogRange.y - viewDepth) / width), FogRange.z);
float3 src = max(scene, 0.0);
float3 display = lerp(src * 12.92, 1.055 * pow(src, 1.0 / 2.4) - 0.055, step(0.0031308, src));
float3 fogDisplay = lerp(FogRGB * 12.92, 1.055 * pow(max(FogRGB, 0.0), 1.0 / 2.4) - 0.055, step(0.0031308, FogRGB));
float3 rgb = lerp(fogDisplay, display, vis);
return lerp(rgb / 12.92, pow((rgb + 0.055) / 1.055, 2.4), step(0.04045, rgb));
""")
for key, source in pins:
    output = 'Color' if source in (scene, depth) else ''
    if not edit.connect_material_expressions(source, output, fog, key):
        raise RuntimeError('Missing fog input ' + key)
if not edit.connect_material_property(fog, '', unreal.MaterialProperty.MP_EMISSIVE_COLOR):
    raise RuntimeError('Could not connect indoor fog')
edit.layout_material_expressions(asset)
edit.recompile_material(asset)
if not unreal.EditorAssetLibrary.save_loaded_asset(asset):
    raise RuntimeError('Cannot save ' + path)
unreal.log('INDOOR_FOG_SAVED: ' + path)
