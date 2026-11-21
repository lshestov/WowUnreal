"""Generate the cooked MH2O material. At runtime the wave frames come from MPQ."""

import unreal


edit = unreal.MaterialEditingLibrary
path = '/Game/Materials/M_WowOutdoorWater'
material = unreal.load_asset(path)
if material is None:
    material = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
        'M_WowOutdoorWater', '/Game/Materials', unreal.Material, unreal.MaterialFactoryNew())

edit.delete_all_material_expressions(material)
material.set_editor_property('shading_model', unreal.MaterialShadingModel.MSM_UNLIT)
material.set_editor_property('blend_mode', unreal.BlendMode.BLEND_TRANSLUCENT)
material.set_editor_property('two_sided', True)


def node(kind):
    return edit.create_material_expression(material, kind)


def parameter(kind, name, value):
    expression = node(kind)
    expression.set_editor_property('parameter_name', name)
    expression.set_editor_property('default_value', value)
    return expression


def connect(source, output, target, input_name):
    if not edit.connect_material_expressions(source, output, target, input_name):
        raise RuntimeError(f'Could not connect {output} to {input_name}')


depth = node(unreal.MaterialExpressionVertexColor)
shallow = parameter(unreal.MaterialExpressionVectorParameter, 'ShallowWater', unreal.LinearColor(.235, .341, .366, .5))
deep = parameter(unreal.MaterialExpressionVectorParameter, 'DeepWater', unreal.LinearColor(.200, .305, .358, 1.0))


def water_gradient(output):
    gradient = node(unreal.MaterialExpressionLinearInterpolate)
    connect(shallow, output, gradient, 'A')
    connect(deep, output, gradient, 'B')
    connect(depth, 'A', gradient, 'Alpha')
    return gradient


tone = water_gradient('RGB')
coverage = water_gradient('A')
wave = node(unreal.MaterialExpressionTextureSampleParameter2D)
wave.set_editor_property('parameter_name', 'WaveFrame')
wave.set_editor_property('texture', unreal.load_asset('/Engine/EngineResources/WhiteSquareTexture'))
wave.set_editor_property('sampler_type', unreal.MaterialSamplerType.SAMPLERTYPE_COLOR)

strength = parameter(unreal.MaterialExpressionScalarParameter, 'WaveStrength', 0.0)
light = parameter(unreal.MaterialExpressionVectorParameter, 'WaterSurfaceLight', unreal.LinearColor(1, 1, 1, 1))
specular = parameter(unreal.MaterialExpressionVectorParameter, 'WaterSunSpecular', unreal.LinearColor(0, 0, 0, 1))
direction = parameter(unreal.MaterialExpressionVectorParameter, 'WaterDirectionToLight', unreal.LinearColor(0, 0, 1, 0))
camera = node(unreal.MaterialExpressionCameraVectorWS)

# The stock shader lights the river-depth color and adds both wave RGB and
# the wave-alpha highlight. UE supplies world fog after this color calculation.
color = node(unreal.MaterialExpressionCustom)
inputs = []
for name in ('Tone', 'Wave', 'WaveAlpha', 'Strength', 'SurfaceLight', 'Specular', 'TowardSun', 'TowardCamera'):
    item = unreal.CustomInput()
    item.set_editor_property('input_name', name)
    inputs.append(item)
color.set_editor_property('inputs', inputs)
color.set_editor_property('output_type', unreal.CustomMaterialOutputType.CMOT_FLOAT3)
color.set_editor_property('code', '''
float3 Ripple = saturate(Wave);
float3 RippleRgb = lerp(12.92 * Ripple, 1.055 * pow(Ripple, 1.0 / 2.4) - 0.055, step(0.0031308, Ripple));
float3 HalfVector = TowardSun + TowardCamera;
float HalfZ = HalfVector.z * rsqrt(max(dot(HalfVector, HalfVector), 1e-6));
float3 Highlight = Specular * pow(saturate(HalfZ), 6.0);
float3 Combined = saturate(Tone * SurfaceLight + Strength * (RippleRgb + (0.25 + Highlight) * WaveAlpha));
return lerp(Combined / 12.92, pow((Combined + 0.055) / 1.055, 2.4), step(0.04045, Combined));
''')
connect(tone, '', color, 'Tone')
connect(wave, 'RGB', color, 'Wave')
connect(wave, 'A', color, 'WaveAlpha')
connect(strength, '', color, 'Strength')
connect(light, 'RGB', color, 'SurfaceLight')
connect(specular, 'RGB', color, 'Specular')
connect(direction, 'RGB', color, 'TowardSun')
connect(camera, '', color, 'TowardCamera')
if not edit.connect_material_property(color, '', unreal.MaterialProperty.MP_EMISSIVE_COLOR):
    raise RuntimeError('Could not connect the liquid color')
if not edit.connect_material_property(coverage, '', unreal.MaterialProperty.MP_OPACITY):
    raise RuntimeError('Could not connect the liquid coverage')

edit.layout_material_expressions(material)
edit.recompile_material(material)
if not unreal.EditorAssetLibrary.save_loaded_asset(material):
    raise RuntimeError('Could not save ' + path)
unreal.log('OUTDOOR_WATER_MATERIAL_SAVED: ' + path)
