"""Cookable character materials with floor-sampled WMO ambient, no game assets."""
import unreal

edit = unreal.MaterialEditingLibrary
options = unreal.SystemLibrary.get_command_line().split()
camera_fade = '-WowCameraFadeMaterialsOnly' in options
translucent = not camera_fade and '-WowCreatureMaterialsOnly' in options
name = 'M_WowCharacterCameraFade' if camera_fade else (
    'M_WowCharacterAlpha' if translucent else 'M_WowCharacter')
path = '/Game/Materials/' + name
asset = unreal.load_asset(path)
if asset is None:
    asset = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
        name, '/Game/Materials', unreal.Material, unreal.MaterialFactoryNew())
edit.delete_all_material_expressions(asset)
asset.set_editor_property('shading_model', unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
asset.set_editor_property('blend_mode', unreal.BlendMode.BLEND_TRANSLUCENT if translucent or camera_fade else unreal.BlendMode.BLEND_MASKED)
if translucent or camera_fade:
    asset.set_editor_property('translucency_lighting_mode', unreal.TranslucencyLightingMode.TLM_SURFACE_PER_PIXEL_LIGHTING)
    asset.set_editor_property('translucency_pass', unreal.MaterialTranslucencyPass.MTP_BEFORE_DOF)
if camera_fade:
    asset.set_editor_property('allow_translucent_custom_depth_writes', True)
    asset.set_editor_property('opacity_mask_clip_value', 0.5)
asset.set_editor_property('two_sided', True)
asset.set_editor_property('used_with_skeletal_mesh', True)

def node(kind):
    return edit.create_material_expression(asset, kind)

def link(source, output, target, input_name):
    names = list(edit.get_material_expression_input_names(target))
    actual = names[0] if input_name not in names and len(names) == 1 else input_name
    if not edit.connect_material_expressions(source, output, target, actual):
        raise RuntimeError('Cannot connect ' + target.get_class().get_name() + '.' + input_name)

def prop(source, output, target):
    if not edit.connect_material_property(source, output, target):
        raise RuntimeError('Cannot connect material property ' + str(target))

def parameter(name, value):
    scalar = node(unreal.MaterialExpressionScalarParameter)
    scalar.set_editor_property('parameter_name', name)
    scalar.set_editor_property('default_value', value)
    return scalar

tex = node(unreal.MaterialExpressionTextureSampleParameter2D)
tex.set_editor_property('parameter_name', 'BaseTexture')
tex.set_editor_property('texture', unreal.load_asset('/Engine/EngineResources/WhiteSquareTexture'))
# A unit inside a WMO receives its own two light terms. Fade out the
# outdoor contribution, including the skylight, on the same material.
room_weight = parameter('WowRoomWeight', 0)
outside = node(unreal.MaterialExpressionOneMinus)
link(room_weight, '', outside, 'Input')
outdoor_base = node(unreal.MaterialExpressionMultiply)
link(tex, 'RGB', outdoor_base, 'A')
link(outside, '', outdoor_base, 'B')
prop(outdoor_base, '', unreal.MaterialProperty.MP_BASE_COLOR)
if translucent or camera_fade:
    coverage = node(unreal.MaterialExpressionCustom)
    coverage.set_editor_property('output_type', unreal.CustomMaterialOutputType.CMOT_FLOAT1)
    sources = [
        ('TextureAlpha', tex, 'A'),
        ('Mode', parameter('TextureAlphaMode', 1), ''),
        ('Cutout', parameter('TextureAlphaCutoff', 1 / 3), ''),
        ('FaceSign', node(unreal.MaterialExpressionTwoSidedSign), ''),
        ('ShowBackfaces', parameter('ShowBackfaces', 1), ''),
    ]
    if camera_fade:
        depth = node(unreal.MaterialExpressionSceneTexture)
        depth.set_editor_property('scene_texture_id', unreal.SceneTextureId.PPI_CUSTOM_DEPTH)
        # UE's depth-only shader disables scene textures. Write the undimmed
        # silhouette there and blend only its nearest surface in the color pass.
        coverage.set_editor_property('code', '''
float AlphaTest = Mode < 0.5 ? 1.0 : step(Cutout, TextureAlpha);
float Surface = AlphaTest * max(saturate(FaceSign), ShowBackfaces);
#if SCENE_TEXTURES_DISABLED
return Surface;
#else
float Tolerance = max(0.01, PixelDepth * 0.00001);
return Surface * step(PixelDepth, CharacterDepth.r + Tolerance) * CameraOpacity;
#endif
''')
        sources.extend([
            ('CharacterDepth', depth, 'Color'),
            ('PixelDepth', node(unreal.MaterialExpressionPixelDepth), ''),
            ('CameraOpacity', parameter('WowCameraFadeOpacity', 1), ''),
        ])
    else:
        # Wrath's alpha test is relative to the current model alpha. Test the
        # original texture alpha before blending the model with the background.
        coverage.set_editor_property('code', '''
float Coverage = Mode < 0.5 ? 1.0 : (Mode < 1.5 ? step(Cutout, TextureAlpha) * TextureAlpha : TextureAlpha);
return DisplayOpacity * Coverage * max(saturate(FaceSign), ShowBackfaces);
''')
        sources.append(('DisplayOpacity', parameter('WowDisplayOpacity', 1), ''))
    inputs = []
    for key, _, _ in sources:
        entry = unreal.CustomInput()
        entry.set_editor_property('input_name', key)
        inputs.append(entry)
    coverage.set_editor_property('inputs', inputs)
    for key, source, output in sources:
        link(source, output, coverage, key)
    prop(coverage, '', unreal.MaterialProperty.MP_OPACITY)
else:
    prop(tex, 'A', unreal.MaterialProperty.MP_OPACITY_MASK)
ambient = node(unreal.MaterialExpressionVectorParameter)
ambient.set_editor_property('parameter_name', 'WowInteriorAmbient')
ambient.set_editor_property('default_value', unreal.LinearColor(0, 0, 0, 1))
emission = node(unreal.MaterialExpressionMultiply)
link(tex, 'RGB', emission, 'A')
link(ambient, '', emission, 'B')

def vector(name):
    value = node(unreal.MaterialExpressionVectorParameter)
    value.set_editor_property('parameter_name', name)
    value.set_editor_property('default_value', unreal.LinearColor(0, 0, 0, 1))
    return value

# These are the M2 lighting bands in display space. Decode only after
# applying the directional term to the texture, just as on WMO surfaces.
room = node(unreal.MaterialExpressionCustom)
room.set_editor_property('output_type', unreal.CustomMaterialOutputType.CMOT_FLOAT3)
# The D3D9 Diffuse_T1 vertex shader clamps the light before interpolating.
# Combiners_Opaque then multiplies by the texture in the pixel shader.
vertex_light = node(unreal.MaterialExpressionCustom)
vertex_light.set_editor_property('output_type', unreal.CustomMaterialOutputType.CMOT_FLOAT3)
vertex_sources = [
    ('Ambient', vector('WowRoomAmbient')),
    ('Diffuse', vector('WowRoomDiffuse')),
    ('Direction', vector('WowRoomDirection')),
    ('Normal', node(unreal.MaterialExpressionVertexNormalWS)),
]
vertex_inputs = []
for key, _ in vertex_sources:
    entry = unreal.CustomInput()
    entry.set_editor_property('input_name', key)
    vertex_inputs.append(entry)
vertex_light.set_editor_property('inputs', vertex_inputs)
vertex_light.set_editor_property('code', '''
return saturate(Ambient + Diffuse * saturate(dot(normalize(Normal), Direction)));
''')
for key, source in vertex_sources:
    link(source, '', vertex_light, key)
interpolated_light = node(unreal.MaterialExpressionVertexInterpolator)
link(vertex_light, '', interpolated_light, 'Input')
bands = [('SurfaceRGB', tex, 'RGB'), ('VertexLight', interpolated_light, '')]
inputs = []
for key, _, _ in bands:
    entry = unreal.CustomInput()
    entry.set_editor_property('input_name', key)
    inputs.append(entry)
room.set_editor_property('inputs', inputs)
room.set_editor_property('code', '''
float3 src = saturate(SurfaceRGB);
float3 encoded = lerp(src * 12.92, 1.055 * pow(src, 1.0 / 2.4) - 0.055, step(0.0031308, src));
float3 shaded = saturate(encoded * VertexLight);
return lerp(shaded / 12.92, pow((shaded + 0.055) / 1.055, 2.4), step(0.04045, shaded));
''')
for key, source, output in bands:
    link(source, output, room, key)
mix = node(unreal.MaterialExpressionLinearInterpolate)
link(emission, '', mix, 'A')
link(room, '', mix, 'B')
link(room_weight, '', mix, 'Alpha')
prop(mix, '', unreal.MaterialProperty.MP_EMISSIVE_COLOR)
for name, value, target in [('Roughness', 1, unreal.MaterialProperty.MP_ROUGHNESS),
                            ('Specular', 0, unreal.MaterialProperty.MP_SPECULAR),
                            ('Metallic', 0, unreal.MaterialProperty.MP_METALLIC)]:
    prop(parameter(name, value), '', target)
edit.layout_material_expressions(asset)
edit.recompile_material(asset)
if not unreal.EditorAssetLibrary.save_loaded_asset(asset):
    raise RuntimeError('Cannot save ' + path)
unreal.log('CHARACTER_LIGHTING_MATERIAL_SAVED: ' + path)
