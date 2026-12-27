"""Build the WMO M2 prop materials with authored per-placement lighting."""
import unreal


edit = unreal.MaterialEditingLibrary


def fog_collection():
    name = 'MPC_WowWmoFog'
    path = '/Game/Materials/' + name
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        return unreal.load_asset(path)
    collection = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
        name, '/Game/Materials', unreal.MaterialParameterCollection, unreal.MaterialParameterCollectionFactoryNew())
    vectors = []
    for parameter, default in (('IndoorFogRange', unreal.LinearColor(0, 0, 1, 0)),
                               ('IndoorFogColor', unreal.LinearColor(0, 0, 0, 0))):
        entry = unreal.CollectionVectorParameter()
        entry.set_editor_property('parameter_name', parameter)
        entry.set_editor_property('default_value', default)
        vectors.append(entry)
    collection.set_editor_property('vector_parameters', vectors)
    if not unreal.EditorAssetLibrary.save_loaded_asset(collection):
        raise RuntimeError('Could not save ' + path)
    return collection


def build(name, additive=False, use_scene_color=True, collection=None):
    path = "/Game/Materials/" + name
    asset = unreal.load_asset(path) if unreal.EditorAssetLibrary.does_asset_exist(path) else None
    if asset is None:
        asset = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
            name, "/Game/Materials", unreal.Material, unreal.MaterialFactoryNew())
    edit.delete_all_material_expressions(asset)
    asset.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    blend = unreal.BlendMode.BLEND_ADDITIVE if additive else unreal.BlendMode.BLEND_MASKED
    asset.set_editor_property("blend_mode", blend)
    asset.set_editor_property("two_sided", True)
    asset.set_editor_property("used_with_instanced_static_meshes", True)
    if additive:
        asset.set_editor_property(
            "translucency_lighting_mode", unreal.TranslucencyLightingMode.TLM_SURFACE_PER_PIXEL_LIGHTING)

    def node(kind):
        return edit.create_material_expression(asset, kind)

    def connect(source, pin, target, target_pin):
        if not edit.connect_material_expressions(source, pin, target, target_pin):
            raise RuntimeError("Could not connect " + target.get_class().get_name() + "." + target_pin)


    def output(source, pin, prop):
        if not edit.connect_material_property(source, pin, prop):
            raise RuntimeError("Could not connect material output " + str(prop))

    def custom(description, names, code):
        expression = node(unreal.MaterialExpressionCustom)
        expression.set_editor_property("description", description)
        expression.set_editor_property("output_type", unreal.CustomMaterialOutputType.CMOT_FLOAT3)
        inputs = []
        for key in names:
            input_pin = unreal.CustomInput()
            input_pin.set_editor_property("input_name", key)
            inputs.append(input_pin)
        expression.set_editor_property("inputs", inputs)
        expression.set_editor_property("code", code)
        return expression

    texture = node(unreal.MaterialExpressionTextureSampleParameter2D)
    texture.set_editor_property("parameter_name", "Layer0Texture")
    texture.set_editor_property("texture", unreal.load_asset("/Engine/EngineResources/WhiteSquareTexture"))

    unlit = node(unreal.MaterialExpressionScalarParameter)
    unlit.set_editor_property("parameter_name", "Unlit")
    unlit.set_editor_property("default_value", 0.0)
    lit = node(unreal.MaterialExpressionOneMinus)
    connect(unlit, "", lit, "")
    primitive = node(unreal.MaterialExpressionVectorParameter)
    primitive.set_editor_property("parameter_name", "WmoPlacementLight")
    primitive.set_editor_property("default_value", unreal.LinearColor(0, 0, 0, 0))
    primitive.set_editor_property("use_custom_primitive_data", True)
    primitive.set_editor_property("primitive_data_index", 0)

    # Per-instance data feeds ISM props. Individual meshes use the same four floats
    # from the primitive. Interpolation keeps the instance lookup at vertex rate.
    tint = node(unreal.MaterialExpressionPerInstanceCustomData3Vector)
    connect(primitive, "RGB", tint, "DefaultValue")
    inside = node(unreal.MaterialExpressionPerInstanceCustomData)
    inside.set_editor_property("data_index", 3)
    connect(primitive, "A", inside, "DefaultValue")
    packed = node(unreal.MaterialExpressionAppendVector)
    connect(tint, "", packed, "A")
    connect(inside, "", packed, "B")
    light = node(unreal.MaterialExpressionVertexInterpolator)
    connect(packed, "", light, "")
    interior = node(unreal.MaterialExpressionComponentMask)
    interior.set_editor_property("r", False)
    interior.set_editor_property("g", False)
    interior.set_editor_property("b", False)
    interior.set_editor_property("a", True)
    connect(light, "", interior, "")
    exterior = node(unreal.MaterialExpressionOneMinus)
    connect(interior, "", exterior, "")
    exterior_lit = node(unreal.MaterialExpressionMultiply)
    connect(exterior, "", exterior_lit, "A")
    connect(lit, "", exterior_lit, "B")
    base = node(unreal.MaterialExpressionMultiply)
    connect(texture, "RGB", base, "A")
    connect(exterior_lit, "", base, "B")
    output(base, "", unreal.MaterialProperty.MP_BASE_COLOR)
    unlit_rgb = texture
    unlit_pin = "RGB"
    if additive:
        # UE multiplies additive RGB by opacity. M2 also applies the batch's texture weight.
        weight = node(unreal.MaterialExpressionScalarParameter)
        weight.set_editor_property("parameter_name", "TextureWeight")
        weight.set_editor_property("default_value", 1.0)
        opacity = node(unreal.MaterialExpressionMultiply)
        connect(texture, "A", opacity, "A")
        connect(weight, "", opacity, "B")
        output(opacity, "", unreal.MaterialProperty.MP_OPACITY)
        if use_scene_color:
            def fog_parameter(name):
                parameter = node(unreal.MaterialExpressionCollectionParameter)
                parameter.set_editor_property("collection", collection)
                parameter.set_editor_property("parameter_name", name)
                return parameter

            no_fog_value = node(unreal.MaterialExpressionScalarParameter)
            no_fog_value.set_editor_property("parameter_name", "WmoNoFog")
            no_fog_value.set_editor_property("default_value", 0.0)
            inputs = (
                ("OpaqueRGB", node(unreal.MaterialExpressionSceneColor), ""),
                ("SourceRGB", texture, "RGB"),
                ("SourceAlpha", opacity, ""),
                ("OpaqueDepth", node(unreal.MaterialExpressionSceneDepth), ""),
                ("SourceDepth", node(unreal.MaterialExpressionPixelDepth), ""),
                ("FogRange", fog_parameter("IndoorFogRange"), ""),
                ("FogRGB", fog_parameter("IndoorFogColor"), ""),
                ("NoFog", no_fog_value, ""),
            )
            unlit_rgb = custom("M2 display-space additive", [name for name, _, _ in inputs], """
if (SourceAlpha < 1.0 / 255.0) return 0.0;
float3 dst = max(OpaqueRGB, 0.0);
float3 src = saturate(SourceRGB);
float3 dstDisplay = lerp(dst * 12.92, 1.055 * pow(dst, 1.0 / 2.4) - 0.055, step(0.0031308, dst));
float3 srcDisplay = lerp(src * 12.92, 1.055 * pow(src, 1.0 / 2.4) - 0.055, step(0.0031308, src));
float3 mixed = saturate(dstDisplay + srcDisplay * SourceAlpha);
if (FogRange.w > 0.5 && FogRange.y > FogRange.x)
{
    const float invWidth = rcp(FogRange.y - FogRange.x);
    // Use the same sky cutoff as M_WowIndoorFog. The cutoff applies to the background only.
    const float opaqueVisibility = OpaqueDepth >= 810000.0 ? 1.0
        : pow(saturate((FogRange.y - OpaqueDepth) * invWidth), FogRange.z);
    if (opaqueVisibility <= 0.0) return 0.0;
    const float sourceVisibility = NoFog > 0.5 ? 1.0
        : pow(saturate((FogRange.y - SourceDepth) * invWidth), FogRange.z);
    float3 fogRGB = max(FogRGB.rgb, 0.0);
    float3 fogDisplay = lerp(fogRGB * 12.92, 1.055 * pow(fogRGB, 1.0 / 2.4) - 0.055, step(0.0031308, fogRGB));
    float3 foggedBackground = lerp(fogDisplay, dstDisplay, opaqueVisibility);
    float3 acceptedGain = min(srcDisplay * (SourceAlpha * sourceVisibility), saturate(1.0 - foggedBackground));
    // Undo post-fog attenuation in display space. Bound the pre-fog gain in distant haze.
    // Fully fogged scenery cannot carry an additive contribution through the existing pass.
    mixed = dstDisplay + acceptedGain / max(0.25, opaqueVisibility);
}
float3 linearMixed = lerp(mixed / 12.92, pow(max(0.0, (mixed + 0.055) / 1.055), 2.4), step(0.04045, mixed));
// Undo the opacity premultiplication performed by Unreal's additive base pass.
return max(linearMixed - dst, 0.0) / SourceAlpha;
            """)
            for name, source, pin in inputs:
                connect(source, pin, unlit_rgb, name)
            unlit_pin = ""

        pivot = node(unreal.MaterialExpressionVectorParameter)
        pivot.set_editor_property("parameter_name", "BillboardPivot")
        pivot.set_editor_property("default_value", unreal.LinearColor(0, 0, 0, 0))
        track = node(unreal.MaterialExpressionVectorParameter)
        track.set_editor_property("parameter_name", "BillboardTrack")
        track.set_editor_property("default_value", unreal.LinearColor(0, 0, 0, -1))
        keys = node(unreal.MaterialExpressionTextureObjectParameter)
        keys.set_editor_property("parameter_name", "BillboardKeys")
        keys.set_editor_property("texture", unreal.load_asset("/Engine/EngineResources/WhiteSquareTexture"))

        epoch_primitive = node(unreal.MaterialExpressionScalarParameter)
        epoch_primitive.set_editor_property("parameter_name", "BillboardEpoch")
        epoch_primitive.set_editor_property("use_custom_primitive_data", True)
        epoch_primitive.set_editor_property("primitive_data_index", 4)
        epoch = node(unreal.MaterialExpressionPerInstanceCustomData)
        epoch.set_editor_property("data_index", 4)
        connect(epoch_primitive, "", epoch, "DefaultValue")

        frame = node(unreal.MaterialExpressionPreviousFrameSwitch)
        past = node(unreal.MaterialExpressionConstant)
        past.set_editor_property("r", 1.0)
        current_pin, previous_pin = edit.get_material_expression_input_names(frame)
        connect(node(unreal.MaterialExpressionConstant), "", frame, current_pin)
        connect(past, "", frame, previous_pin)
        billboard = custom("M2 spherical billboard", ("Pivot", "Track", "Keys", "Epoch", "Previous"), """
if (Pivot.w == 0.0) return 0.0;
const bool previous = Previous > 0.0;
const float4x4 model = previous ? GetPrevLocalToWorldDF(Parameters).M : GetLocalToWorldDF(Parameters).M;
const float4x4 camera = previous ? ResolvedView.PrevCameraViewToTranslatedWorld : ResolvedView.CameraViewToTranslatedWorld;
float3 scale = 1.0;
const int count = (int)Track.x;
if (count > 0)
{
    const float clock = previous ? ResolvedView.PrevFrameGameTime : ResolvedView.GameTime;
    const float phase = Track.w >= 0.0 ? Track.w : floor(max(0.0, clock - Epoch) * 1000.0);
    const float time = fmod(phase, Track.y);
    int lo = 0;
    int hi = count - 1;
    while (hi > lo + 1)
    {
        const int mid = (lo + hi) >> 1;
        if (time < Keys.Load(int3(mid, 0, 0)).w) hi = mid;
        else lo = mid;
    }
    const float4 a = Keys.Load(int3(lo, 0, 0));
    const float4 b = Keys.Load(int3(hi, 0, 0));
    scale = Track.z == 0.0 ? (time >= b.w ? b.xyz : a.xyz)
                           : lerp(a.xyz, b.xyz, saturate((time - a.w) / max(1.0, b.w - a.w)));
}
const float3 offset = GetPositionInstanceSpace(Parameters) - Pivot.xyz;
const float3 modelScale = float3(length(model[0].xyz), length(model[1].xyz), length(model[2].xyz));
const float3 facing = offset * modelScale * scale;
// CM2Model spherical billboard maps M2 X/Y/Z to -forward/right/up. UE stores M2 Y/X/Z.
return facing.x * camera[0].xyz - facing.y * camera[2].xyz + facing.z * camera[1].xyz
       - mul(offset, (float3x3)model);
        """)
        for value, name in ((pivot, "Pivot"), (track, "Track")):
            packed_value = node(unreal.MaterialExpressionAppendVector)
            connect(value, "RGB", packed_value, "A")
            connect(value, "A", packed_value, "B")
            connect(packed_value, "", billboard, name)
        connect(keys, "", billboard, "Keys")
        connect(epoch, "", billboard, "Epoch")
        connect(frame, "", billboard, "Previous")
        output(billboard, "", unreal.MaterialProperty.MP_WORLD_POSITION_OFFSET)
    else:
        alpha_key = node(unreal.MaterialExpressionScalarParameter)
        alpha_key.set_editor_property("parameter_name", "AlphaKey")
        alpha_key.set_editor_property("default_value", 0.0)
        # CM2SceneRender::SetupMaterial sets the reference to 224/255 for AlphaKey.
        alpha_passes = node(unreal.MaterialExpressionStep)
        alpha_passes.set_editor_property("const_y", 224.0 / 255.0)
        connect(texture, "A", alpha_passes, "X")
        mask = node(unreal.MaterialExpressionLinearInterpolate)
        connect(texture, "A", mask, "A")
        connect(alpha_passes, "", mask, "B")
        connect(alpha_key, "", mask, "Alpha")
        output(mask, "", unreal.MaterialProperty.MP_OPACITY_MASK)
    specular = node(unreal.MaterialExpressionMultiply)
    specular.set_editor_property("const_b", 0.5)
    connect(exterior_lit, "", specular, "A")
    output(specular, "", unreal.MaterialProperty.MP_SPECULAR)

    # CMapStaticEntity::AdjustLightmap limits directional and ambient brightness
    # while preserving hue. CMapDoodadDef::SelectLights uses a fixed room direction.
    room = custom("WMO interior prop light", ("Placement", "NormalWS", "Albedo"), """
float3 tint = Placement.rgb;
float brightest = max(1.0/255.0, max(tint.r, max(tint.g, tint.b)));
float3 ambient = tint * min(1.0, (96.0/255.0)/brightest);
float3 diffuse = tint * max(1.0, (112.0/255.0)/brightest);
float cosine = saturate(dot(NormalWS, float3(0.30822, -0.30822, 0.9)));
// The original client lights the display-space BLP sample. Unreal has already
// decoded that texture to linear RGB; convert back for the original multiply.
float3 linearColor = saturate(Albedo);
float3 displayColor = lerp(linearColor * 12.92, 1.055 * pow(linearColor, 1.0/2.4) - 0.055,
                           step(0.0031308, linearColor));
float3 lit = saturate(displayColor * saturate(ambient + diffuse * cosine));
return lerp(lit / 12.92, pow((lit + 0.055) / 1.055, 2.4), step(0.04045, lit)) * Placement.a;
    """)
    connect(light, "", room, "Placement")
    connect(node(unreal.MaterialExpressionPixelNormalWS), "", room, "NormalWS")
    connect(texture, "RGB", room, "Albedo")
    # CM2SceneRender::SetupMaterial moves diffuse into emissive on unlit passes.
    emissive = node(unreal.MaterialExpressionLinearInterpolate)
    connect(room, "", emissive, "A")
    connect(unlit_rgb, unlit_pin, emissive, "B")
    connect(unlit, "", emissive, "Alpha")
    output(emissive, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    roughness = node(unreal.MaterialExpressionConstant)
    roughness.set_editor_property("r", 0.85)
    output(roughness, "", unreal.MaterialProperty.MP_ROUGHNESS)
    edit.layout_material_expressions(asset)
    edit.recompile_material(asset)
    if not unreal.EditorAssetLibrary.save_loaded_asset(asset):
        raise RuntimeError("Could not save " + name)


if '-WowWmoPropAddOnly' not in unreal.SystemLibrary.get_command_line().split():
    build("M_WowWmoProp")
collection = fog_collection()
build("M_WowWmoPropAdd", additive=True, collection=collection)

if "-WowAuditWmoAdditiveVariants" in unreal.SystemLibrary.get_command_line().split():
    build("M_WowWmoPropAddAuditLinear", additive=True, use_scene_color=False)
