"""Generate the four stock-style world glow passes for Windows SDR."""
import unreal


edit = unreal.MaterialEditingLibrary
directory = '/Game/Materials'
downsample = 'WowGlowQuarter'
horizontal = 'WowGlowHorizontal'
vertical = 'WowGlowVertical'

# Work in view-rect coordinates even if the RHI pads the underlying allocation.
# Adjacent center-to-center UVs are one physical texel apart in either dimension.
source_geometry = """
const uint source = Tex.ID;
const float2 size = GetSceneTextureViewSize(source).xy;
const float4 rect = GetSceneTextureUVMinMax(source);
const float2 texel = (rect.zw - rect.xy) / max(size - 1.0, 1.0);
const float2 dstPixel = floor(GetPixelPosition(Parameters));
"""
downsample_code = source_geometry + """
// D3D9 samples this quad at integer output pixels. Its source UV starts at
// the first texel center, with the original Box4 offsets in source pixels.
const float2 quarterSize = max(floor(size * 0.25), 1.0);
const float2 center = rect.xy + size * texel * min(dstPixel, quarterSize - 1.0) / quarterSize;
const float2 lo = center - 1.5 * texel;
const float2 hi = center + 0.5 * texel;
float3 color = SceneTextureLookup(clamp(lo, rect.xy, rect.zw), source, true).rgb;
color += SceneTextureLookup(clamp(float2(hi.x, lo.y), rect.xy, rect.zw), source, true).rgb;
color += SceneTextureLookup(clamp(hi, rect.xy, rect.zw), source, true).rgb;
color += SceneTextureLookup(clamp(float2(lo.x, hi.y), rect.xy, rect.zw), source, true).rgb;
// FFX uses an 8-bit ARGB intermediate even on the first blur pass.
return round(saturate(color * 0.25) * 255.0) / 255.0;
"""
gauss_code = source_geometry + """
// The full-size Scene node supplies its input view size independently of
// the quarter-size texture. Four bilinear taps implement the stock kernel.
const float2 fullSize = GetSceneTextureViewSize(Scene.ID).xy;
const float2 quarterSize = min(size, max(floor(fullSize * 0.25), 1.0));
const float2 last = rect.xy + (quarterSize - 1.0) * texel;
const float2 center = rect.xy + min(dstPixel, quarterSize - 1.0) * texel;
const float2 axis = texel * DIRECTION;
float3 nearColor = SceneTextureLookup(clamp(center - 0.5 * axis, rect.xy, last), source, true).rgb;
nearColor += SceneTextureLookup(clamp(center + 0.5 * axis, rect.xy, last), source, true).rgb;
float3 farColor = SceneTextureLookup(clamp(center - 2.5 * axis, rect.xy, last), source, true).rgb;
farColor += SceneTextureLookup(clamp(center + 2.5 * axis, rect.xy, last), source, true).rgb;
return round(saturate(0.375 * nearColor + 0.125 * farColor) * 255.0) / 255.0;
"""
composite_code = source_geometry + """
// Sample the full-resolution image at its native pixel centers. The
// quarter image uses the source-center convention from the stock FFX quad.
const float2 fullSize = GetSceneTextureViewSize(Scene.ID).xy;
const float2 quarterSize = min(size, max(floor(fullSize * 0.25), 1.0));
const float2 last = rect.xy + (quarterSize - 1.0) * texel;
const float2 tap = rect.xy + (dstPixel / fullSize) * quarterSize * texel;
const float2 sceneUV = GetDefaultSceneTextureUV(Parameters, Scene.ID);
const float2 screen = (dstPixel + 0.5) / fullSize;
[branch] if (EffectMode > 2.5)
{
    // Approximate the original polar seed/propagation history with an
    // advected density field. Keep the DBC tint, decay and combine.
    const float3 original = SceneTextureLookup(sceneUV, Scene.ID, false).rgb;
    const float2 polar = screen * 2.0 - 1.0;
    const float radius = length(polar);
    const float angle = atan2(polar.y, polar.x + 0.00001);
    const float fade = saturate(EffectAge / 3.0);
    const float spin = angle + radius * 2.2 - EffectAge * 0.16;
    const float field = 0.57 + 0.21*sin(7.0*spin + radius*13.0) +
        0.15*sin(11.0*spin - radius*17.0 - EffectAge*0.42) + 0.07*cos(19.0*angle + EffectAge*1.7);
    const float alpha = saturate(field * MistOpacity - (1.0 - saturate(radius)) * MistDecay * 64.0);
    const float3 grey = dot(original, float3(1.0/3.0, 1.0/3.0, 1.0/3.0)).xxx;
    const float3 washed = lerp(lerp(original, grey, saturate(MistDensity*fade)), 1.0, 0.1*fade);
    return lerp(washed, float3(MistRed, MistGreen, MistBlue), alpha*fade);
}
[branch] if (EffectMode > 1.5)
{
    // Approximate the original moving blur grid in screen space, using its
    // four directional taps and the 750 ms combine transition.
    const float4 bounds = GetSceneTextureUVMinMax(Scene.ID);
    const float2 stepUV = (bounds.zw - bounds.xy) / max(fullSize - 1.0, 1.0);
    const float angle = EffectHeading + 0.5*cos(NetherMotionSeconds*2.0) +
        1.5*sin(6.0*screen.x + NetherMotionSeconds)*cos(5.0*screen.y - NetherMotionSeconds*0.75);
    const float2 delta = float2(cos(angle),sin(angle)) * 8.0 * stepUV.x;
    const float3 original = SceneTextureLookup(sceneUV, Scene.ID, false).rgb;
    float3 smear = 0.0;
    [unroll] for (int i=0; i<4; ++i)
        smear += SceneTextureLookup(clamp(sceneUV + delta * float(i), bounds.xy, bounds.zw), Scene.ID, true).rgb;
    const float3 combined = 0.25*smear + 0.5*original;
    const float3 toned = (0.5*combined + dot(combined, float3(1.0/6.0,1.0/6.0,1.0/6.0))) * float3(0.6,0.6,0.78);
    return saturate(lerp(original, toned, min(EffectAge,0.75)));
}
float2 wave = 0.0;
float3 scene;
[branch] if (WaveStrength > 0.0)
{
    // PassGlowWave rotates the D3D9 texel centers by 10 degrees, then
    // scales Y by 0.88. Each axis scrolls independently over 128 texels.
    const float2 center = dstPixel + 0.5;
    const float2 rotated = float2(dot(center, float2(0.98480775, -0.17364818)),
                                 dot(center, float2(0.17364818, 0.98480775)));
    const float2 periods = float2(3174.0, 2805.0);
    const float2 phase = fmod(floor(WaveTimeSeconds * 1000.0), periods) / periods;
    const float2 waveTexel = rotated * float2(1.0, 0.88) + 128.0 * phase - 0.5;

    // Recreate the wrapped, bilinear lookup of the signed 8-bit wave map.
    // The map uses the cubic approximation from CMath::sin_.
    const float2 index = floor(waveTexel);
    const float4 halfTurns = float4(index, index + 1.0) / 64.0 - 0.5;
    const float4 t = frac(halfTurns);
    const float4 sign = 1.0 - 4.0 * frac(floor(halfTurns) * 0.5);
    const float4 samples = (1.0 - t * ((6.0 - 4.0 * t) * t)) * sign;
    const float4 normalized = clamp(trunc(samples * 128.0), -127.0, 127.0) / 127.0;
    wave = lerp(normalized.xy, normalized.zw, frac(waveTexel)) * saturate(WaveStrength);

    const float4 sceneRect = GetSceneTextureUVMinMax(Scene.ID);
    const float2 sceneTexel = (sceneRect.zw - sceneRect.xy) / max(fullSize - 1.0, 1.0);
    const float2 shiftedSceneUV = clamp(sceneUV + 3.0 * wave * sceneTexel, sceneRect.xy, sceneRect.zw);
    scene = SceneTextureLookup(shiftedSceneUV, Scene.ID, true).rgb;
}
else
{
    scene = SceneTextureLookup(sceneUV, Scene.ID, false).rgb;
}
const float2 shiftedBlurUV = clamp(tap + 0.75 * wave * texel, rect.xy, last);
const float3 blurred = SceneTextureLookup(shiftedBlurUV, source, true).rgb;
[branch] if (EffectMode > 0.5)
{
    // The 12340 death pass uses .144 as the blue weight.
    const float grey = saturate(dot(scene + blurred*blurred*GlowStrength, float3(0.299,0.587,0.144)));
    return saturate(grey + float3(83.0,147.0,168.0) * (4.0/255.0) * grey * (1.0-grey));
}
return saturate(lerp(scene, blurred, saturate(BlurStrength)) + blurred * blurred * GlowStrength);
"""


def scene_input(asset, name):
    node = edit.create_material_expression(asset, unreal.MaterialExpressionUserSceneTexture)
    node.set_editor_property('user_scene_texture', name)
    node.set_editor_property('filtered', True)
    node.set_editor_property('clamped', True)
    return node


def build(name, priority, source, code, output=None, uses_scene=False):
    path = directory + '/' + name
    asset = unreal.load_asset(path) if unreal.EditorAssetLibrary.does_asset_exist(path) else None
    if asset is None:
        asset = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
            name, directory, unreal.Material, unreal.MaterialFactoryNew())
    edit.delete_all_material_expressions(asset)
    asset.set_editor_property('material_domain', unreal.MaterialDomain.MD_POST_PROCESS)
    asset.set_editor_property('blendable_location', unreal.BlendableLocation.BL_SCENE_COLOR_AFTER_TONEMAPPING)
    asset.set_editor_property('blendable_priority', priority)
    asset.set_editor_property('disable_pre_exposure_scale', True)

    if output:
        asset.set_editor_property('user_scene_texture', output)
        asset.set_editor_property('user_texture_divisor', unreal.IntPoint(4, 4))
    else:
        asset.set_editor_property('user_scene_texture', unreal.Name('None'))

    custom = edit.create_material_expression(asset, unreal.MaterialExpressionCustom)
    custom.set_editor_property('description', name)
    custom.set_editor_property('output_type', unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    pins = [('Tex', scene_input(asset, source))]
    if uses_scene:
        pins.append(('Scene', scene_input(asset, 'SceneColor')))
    if not output:
        for key in ('GlowStrength', 'BlurStrength', 'WaveStrength', 'WaveTimeSeconds',
                    'EffectMode', 'EffectAge', 'EffectHeading', 'NetherMotionSeconds', 'MistRed', 'MistGreen',
                    'MistBlue', 'MistOpacity', 'MistDecay', 'MistDensity'):
            strength = edit.create_material_expression(asset, unreal.MaterialExpressionScalarParameter)
            strength.set_editor_property('parameter_name', key)
            strength.set_editor_property('default_value', 0)
            pins.append((key, strength))

    inputs = []
    for key, _ in pins:
        item = unreal.CustomInput()
        item.set_editor_property('input_name', key)
        inputs.append(item)
    custom.set_editor_property('inputs', inputs)
    custom.set_editor_property('code', code)
    for key, expression in pins:
        if not edit.connect_material_expressions(expression, '', custom, key):
            raise RuntimeError(f'{path} could not connect {key}')
    if not edit.connect_material_property(custom, '', unreal.MaterialProperty.MP_EMISSIVE_COLOR):
        raise RuntimeError(f'{path} could not connect Emissive Color')
    edit.layout_material_expressions(asset)
    edit.recompile_material(asset)
    if not unreal.EditorAssetLibrary.save_loaded_asset(asset):
        raise RuntimeError(f'Cannot save {path}')
    unreal.log(f'WORLD_GLOW_MATERIAL_SAVED: {path}')


if '-WowWorldGlowCompositeOnly' not in unreal.SystemLibrary.get_command_line().split():
    build('M_WowWorldGlowDownsample', 10, 'SceneColor', downsample_code, downsample)
    build('M_WowWorldGlowHorizontal', 11, downsample,
          gauss_code.replace('DIRECTION', 'float2(1.0, 0.0)'), horizontal, uses_scene=True)
    build('M_WowWorldGlowVertical', 12, horizontal,
          gauss_code.replace('DIRECTION', 'float2(0.0, 1.0)'), vertical, uses_scene=True)
build('M_WowWorldGlowComposite', 13, vertical, composite_code, uses_scene=True)
