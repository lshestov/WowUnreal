"""Build the WMO M2 prop materials with authored per-placement lighting."""
import unreal


edit = unreal.MaterialEditingLibrary


def build(name, additive=False):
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
    if additive:
        # UE multiplies additive RGB by opacity. M2 also applies the batch's texture weight.
        weight = node(unreal.MaterialExpressionScalarParameter)
        weight.set_editor_property("parameter_name", "TextureWeight")
        weight.set_editor_property("default_value", 1.0)
        opacity = node(unreal.MaterialExpressionMultiply)
        connect(texture, "A", opacity, "A")
        connect(weight, "", opacity, "B")
        output(opacity, "", unreal.MaterialProperty.MP_OPACITY)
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
    room = node(unreal.MaterialExpressionCustom)
    room.set_editor_property("description", "WMO interior prop light")
    room.set_editor_property("output_type", unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    inputs = []
    for key in ("Placement", "NormalWS", "Albedo"):
        input_pin = unreal.CustomInput()
        input_pin.set_editor_property("input_name", key)
        inputs.append(input_pin)
    room.set_editor_property("inputs", inputs)
    room.set_editor_property("code", """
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
    connect(texture, "RGB", emissive, "B")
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
build("M_WowWmoPropAdd", additive=True)
