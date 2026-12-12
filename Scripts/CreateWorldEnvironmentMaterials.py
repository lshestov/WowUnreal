"""Create the cookable environment materials used by WowSkyManager.

Run UnrealEditor-Cmd with -EnablePlugins=PythonScriptPlugin,EditorScriptingUtilities
-run=pythonscript -script=<absolute path to this file>.
These graphs contain no game textures or other Blizzard assets.
"""
import unreal
import os

editing = unreal.MaterialEditingLibrary


def material(name, blend):
    path = '/Game/Materials/' + name
    asset = unreal.load_asset(path)
    if asset is None:
        asset = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
            name, '/Game/Materials', unreal.Material, unreal.MaterialFactoryNew())
    editing.delete_all_material_expressions(asset)
    asset.set_editor_property('shading_model', unreal.MaterialShadingModel.MSM_UNLIT)
    asset.set_editor_property('blend_mode', blend)
    asset.set_editor_property('two_sided', True)
    return asset


def vector(asset, name, color):
    node = editing.create_material_expression(asset, unreal.MaterialExpressionVectorParameter)
    node.set_editor_property('parameter_name', name)
    node.set_editor_property('default_value', unreal.LinearColor(*color))
    return node


def blend(asset, a, b, alpha):
    node = editing.create_material_expression(asset, unreal.MaterialExpressionLinearInterpolate)
    editing.connect_material_expressions(a, '', node, 'A')
    editing.connect_material_expressions(b, '', node, 'B')
    editing.connect_material_expressions(alpha, 'R', node, 'Alpha')
    return node


def create_sky():
    sky = material('M_WowSky', unreal.BlendMode.BLEND_OPAQUE)
    sky.set_editor_property('is_sky', True)
    top = vector(sky, 'SkyTopColor', (0.2, 0.4, 0.8, 1.0))
    middle = vector(sky, 'SkyMiddleColor', (0.4, 0.6, 1.0, 1.0))
    horizon = vector(sky, 'SkyHorizonColor', (0.7, 0.75, 0.85, 1.0))
    band = vector(sky, 'SkyBand1Color', (0.5, 0.6, 0.9, 1.0))
    vector(sky, 'SkySmogColor', (0.6, 0.65, 0.7, 1.0))
    height = editing.create_material_expression(sky, unreal.MaterialExpressionVertexColor)
    lower = blend(sky, horizon, band, height)
    upper = blend(sky, middle, top, height)
    gradient = blend(sky, lower, upper, height)
    editing.connect_material_property(gradient, '', unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    return sky

def create_cloud():
    cloud = material('M_WowCloud', unreal.BlendMode.BLEND_TRANSLUCENT)
    cloud.set_editor_property('use_translucency_vertex_fog', False)
    color = vector(cloud, 'CloudColor', (0.9, 0.92, 0.95, 1.0))
    opacity = editing.create_material_expression(cloud, unreal.MaterialExpressionScalarParameter)
    opacity.set_editor_property('parameter_name', 'CloudOpacity')
    opacity.set_editor_property('default_value', 0.3)
    vertex_color = editing.create_material_expression(cloud, unreal.MaterialExpressionVertexColor)
    faded = editing.create_material_expression(cloud, unreal.MaterialExpressionMultiply)
    editing.connect_material_expressions(opacity, '', faded, 'A')
    editing.connect_material_expressions(vertex_color, 'A', faded, 'B')
    editing.connect_material_property(color, '', unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    editing.connect_material_property(faded, '', unreal.MaterialProperty.MP_OPACITY)
    return cloud

def connect_disc(source, output, target, pin):
    # UE exposes an unnamed socket on some one-input nodes, including Saturate.
    inputs = list(editing.get_material_expression_input_names(target))
    actual = inputs[0] if len(inputs) == 1 else pin
    if not editing.connect_material_expressions(source, output, target, actual):
        raise RuntimeError(f'Cannot connect {target.get_class().get_name()}.{pin} ({inputs})')


def create_celestial_disc():
    disc = material('M_WowCelestialDisc', unreal.BlendMode.BLEND_ADDITIVE)
    disc.set_editor_property('use_translucency_vertex_fog', False)
    color = vector(disc, 'DiscColor', (1.0, 1.0, 1.0, 1.0))
    texture = editing.create_material_expression(disc, unreal.MaterialExpressionTextureSampleParameter2D)
    texture.set_editor_property('parameter_name', 'DiscTexture')
    texture.set_editor_property('texture', unreal.load_asset('/Engine/EngineResources/WhiteSquareTexture'))
    tinted = editing.create_material_expression(disc, unreal.MaterialExpressionMultiply)
    connect_disc(texture, 'RGB', tinted, 'A')
    connect_disc(color, '', tinted, 'B')
    editing.connect_material_property(tinted, '', unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    height = editing.create_material_expression(disc, unreal.MaterialExpressionSubtract)
    world = editing.create_material_expression(disc, unreal.MaterialExpressionWorldPosition)
    camera = editing.create_material_expression(disc, unreal.MaterialExpressionCameraPositionWS)
    connect_disc(world, '', height, 'A')
    connect_disc(camera, '', height, 'B')
    z = editing.create_material_expression(disc, unreal.MaterialExpressionComponentMask)
    z.set_editor_property('r', False)
    z.set_editor_property('g', False)
    z.set_editor_property('b', True)
    connect_disc(height, '', z, 'Input')
    ramp = editing.create_material_expression(disc, unreal.MaterialExpressionScalarParameter)
    ramp.set_editor_property('parameter_name', 'HorizonFadeHeight')
    ramp.set_editor_property('default_value', 28333.333)
    fraction = editing.create_material_expression(disc, unreal.MaterialExpressionDivide)
    connect_disc(z, '', fraction, 'A')
    connect_disc(ramp, '', fraction, 'B')
    fade = editing.create_material_expression(disc, unreal.MaterialExpressionSaturate)
    connect_disc(fraction, '', fade, 'Input')
    opacity = editing.create_material_expression(disc, unreal.MaterialExpressionMultiply)
    connect_disc(texture, 'A', opacity, 'A')
    connect_disc(fade, '', opacity, 'B')
    editing.connect_material_property(opacity, '', unreal.MaterialProperty.MP_OPACITY)
    return disc


def save(asset):
    editing.layout_material_expressions(asset)
    editing.recompile_material(asset)
    if not unreal.EditorAssetLibrary.save_loaded_asset(asset):
        raise RuntimeError('Cannot save ' + asset.get_path_name())
    unreal.log('WORLD_ENVIRONMENT_MATERIAL_SAVED: ' + asset.get_path_name())


def create_distant_terrain():
    distant = material('M_WowDistantTerrain', unreal.BlendMode.BLEND_OPAQUE)
    distant.set_editor_property('shading_model', unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    color = vector(distant, 'BaseColor', (0.3, 0.4, 0.2, 1.0))
    editing.connect_material_property(color, '', unreal.MaterialProperty.MP_BASE_COLOR)
    roughness = editing.create_material_expression(distant, unreal.MaterialExpressionConstant)
    roughness.set_editor_property('r', 1.0)
    editing.connect_material_property(roughness, '', unreal.MaterialProperty.MP_ROUGHNESS)
    return distant


def create_liquid(name, masked, glow):
    liquid = material(name, unreal.BlendMode.BLEND_MASKED if masked else unreal.BlendMode.BLEND_OPAQUE)
    liquid.set_editor_property('shading_model', unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    liquid.set_editor_property('opacity_mask_clip_value', 0.1)
    tint = editing.create_material_expression(liquid, unreal.MaterialExpressionVertexColor)
    uv = editing.create_material_expression(liquid, unreal.MaterialExpressionTextureCoordinate)
    panner = editing.create_material_expression(liquid, unreal.MaterialExpressionPanner)
    panner.set_editor_property('speed_x', 0.02)
    panner.set_editor_property('speed_y', 0.015)
    editing.connect_material_expressions(uv, '', panner, 'Coordinate')
    noise = editing.create_material_expression(liquid, unreal.MaterialExpressionNoise)
    noise.set_editor_property('scale', 8.0)
    noise.set_editor_property('levels', 2)
    editing.connect_material_expressions(panner, '', noise, 'Position')
    variation = editing.create_material_expression(liquid, unreal.MaterialExpressionMultiply)
    variation.set_editor_property('const_b', 0.08)
    editing.connect_material_expressions(noise, '', variation, 'A')
    color = editing.create_material_expression(liquid, unreal.MaterialExpressionAdd)
    editing.connect_material_expressions(tint, '', color, 'A')
    editing.connect_material_expressions(variation, '', color, 'B')
    editing.connect_material_property(color, '', unreal.MaterialProperty.MP_BASE_COLOR)
    if masked:
        editing.connect_material_property(tint, 'A', unreal.MaterialProperty.MP_OPACITY_MASK)
    roughness = editing.create_material_expression(liquid, unreal.MaterialExpressionConstant)
    roughness.set_editor_property('r', 0.15 if masked else 0.5)
    editing.connect_material_property(roughness, '', unreal.MaterialProperty.MP_ROUGHNESS)
    if glow:
        emissive = editing.create_material_expression(liquid, unreal.MaterialExpressionMultiply)
        emissive.set_editor_property('const_b', glow)
        editing.connect_material_expressions(tint, '', emissive, 'A')
        editing.connect_material_property(emissive, '', unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    return liquid


if os.environ.get('WOWUNREAL_SKY_MATERIALS_ONLY') != 'disc':
    save(create_cloud())
save(create_celestial_disc())
if os.environ.get('WOWUNREAL_SKY_MATERIALS_ONLY') not in ('1', 'disc'):
    save(create_sky())
    save(create_distant_terrain())
    for liquid in [('M_WowWater', True, 0.0), ('M_WowLava', False, 2.0), ('M_WowSlime', False, 0.25)]:
        save(create_liquid(*liquid))
