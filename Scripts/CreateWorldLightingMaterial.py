"""Create a cookable WMO material; game textures remain in the user's MPQs."""
import unreal

editing = unreal.MaterialEditingLibrary


def build(name, environment=False, composite=False):
    path = '/Game/Materials/' + name
    asset = unreal.load_asset(path)
    if asset is None:
        asset = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
            name, '/Game/Materials', unreal.Material, unreal.MaterialFactoryNew())
    editing.delete_all_material_expressions(asset)
    asset.set_editor_property('shading_model', unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    asset.set_editor_property('blend_mode', unreal.BlendMode.BLEND_MASKED)
    asset.set_editor_property('two_sided', True)
    def node(kind):
        return editing.create_material_expression(asset, kind)
    def connect(source, output, target, input_name):
        names = list(editing.get_material_expression_input_names(target))
        actual = names[0] if input_name not in names and len(names) == 1 else input_name
        if not editing.connect_material_expressions(source, output, target, actual):
            raise RuntimeError('Cannot connect ' + target.get_class().get_name() + '.' + input_name + ': ' + str(names))
    def scalar(name, value):
        result = node(unreal.MaterialExpressionScalarParameter)
        result.set_editor_property('parameter_name', name)
        result.set_editor_property('default_value', value)
        return result


    def custom(description, output_type, **connections):
        result = node(unreal.MaterialExpressionCustom)
        result.set_editor_property('description', description)
        result.set_editor_property('output_type', output_type)
        inputs = []
        for name in connections:
            entry = unreal.CustomInput()
            entry.set_editor_property('input_name', name)
            inputs.append(entry)
        result.set_editor_property('inputs', inputs)
        for name, (source, output) in connections.items():
            connect(source, output, result, name)
        return result

    def environment_fill(base_texture, fill, interior_light, lit_surface):
        # The Wrath T1_Refl vertex shader uses the signed XY of the reflected
        # view-space incident vector. UVs interpolate across the triangle.
        camera = node(unreal.MaterialExpressionCameraPositionWS)
        position = node(unreal.MaterialExpressionWorldPosition)
        normal = node(unreal.MaterialExpressionVertexNormalWS)
        delta = node(unreal.MaterialExpressionSubtract)
        connect(position, '', delta, 'A')
        connect(camera, '', delta, 'B')
        incident = node(unreal.MaterialExpressionNormalize)
        connect(delta, '', incident, '')
        reflection = custom('Wrath WMO reflection vector', unreal.CustomMaterialOutputType.CMOT_FLOAT3,
                            Incident=(incident, ''), Normal=(normal, ''))
        reflection.set_editor_property('code', 'return reflect(Incident, normalize(Normal));')
        view = node(unreal.MaterialExpressionTransform)
        view.set_editor_property('transform_source_type', unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_WORLD)
        view.set_editor_property('transform_type', unreal.MaterialVectorCoordTransform.TRANSFORM_VIEW)
        connect(reflection, '', view, '')
        xy = node(unreal.MaterialExpressionComponentMask)
        xy.set_editor_property('r', True)
        xy.set_editor_property('g', True)
        xy.set_editor_property('b', False)
        xy.set_editor_property('a', False)
        connect(view, '', xy, '')
        interpolated = node(unreal.MaterialExpressionVertexInterpolator)
        connect(xy, '', interpolated, '')
        environment_texture = node(unreal.MaterialExpressionTextureSampleParameter2D)
        environment_texture.set_editor_property('parameter_name', 'EnvironmentTexture')
        environment_texture.set_editor_property('texture', unreal.load_asset('/Engine/EngineResources/WhiteSquareTexture'))
        connect(interpolated, '', environment_texture, 'UVs')
        metal = scalar('TintEnvironmentWithBase', 0)
        # Env adds tex1 * tex0.a in encoded RGB. EnvMetal also multiplies
        # by tex0.rgb. The alpha is a reflection mask for both effects.
        # For halves of the surface lit by Unreal, use albedo as the
        # reference for converting this additive contribution to linear.
        combine = custom('Wrath WMO environment blend', unreal.CustomMaterialOutputType.CMOT_FLOAT3,
                         Base=(base_texture, 'RGB'), Mask=(base_texture, 'A'),
                         Env=(environment_texture, 'RGB'), Fill=(fill, ''), Interior=(interior_light, ''),
                         Lit=(lit_surface, ''), Metal=(metal, ''))
        combine.set_editor_property('code', '''float3 base = saturate(Base);
float3 env = saturate(Env);
float3 reference = saturate(lerp(base, Fill, Interior * Lit));
float3 baseEncoded = lerp(12.92 * base, 1.055 * pow(base, 1.0 / 2.4) - 0.055, step(0.0031308, base));
float3 envEncoded = lerp(12.92 * env, 1.055 * pow(env, 1.0 / 2.4) - 0.055, step(0.0031308, env));
float3 referenceEncoded = lerp(12.92 * reference, 1.055 * pow(reference, 1.0 / 2.4) - 0.055,
                               step(0.0031308, reference));
float3 combined = saturate(referenceEncoded + envEncoded * Mask * lerp(1, baseEncoded, Metal));
float3 combinedLinear = lerp(combined / 12.92, pow((combined + 0.055) / 1.055, 2.4), step(0.04045, combined));
return Fill + max(0, combinedLinear - reference);''')
        return combine


    texture = node(unreal.MaterialExpressionTextureSampleParameter2D)
    texture.set_editor_property('parameter_name', 'Layer0Texture')
    texture.set_editor_property('texture', unreal.load_asset('/Engine/EngineResources/WhiteSquareTexture'))
    surface_rgb = (texture, 'RGB')
    surface_alpha = (texture, 'A')
    if composite:
        secondary_uv = node(unreal.MaterialExpressionTextureCoordinate)
        secondary_uv.set_editor_property('coordinate_index', 1)
        secondary = node(unreal.MaterialExpressionTextureSampleParameter2D)
        secondary.set_editor_property('parameter_name', 'Layer1Texture')
        secondary.set_editor_property('texture', unreal.load_asset('/Engine/EngineResources/WhiteSquareTexture'))
        connect(secondary_uv, '', secondary, 'UVs')

        blend_uv = node(unreal.MaterialExpressionTextureCoordinate)
        blend_uv.set_editor_property('coordinate_index', 2)
        weight = node(unreal.MaterialExpressionComponentMask)
        weight.set_editor_property('r', True)
        weight.set_editor_property('g', False)
        weight.set_editor_property('b', False)
        weight.set_editor_property('a', False)
        connect(blend_uv, '', weight, 'Input')

        # MapObjComposite blends the two BLPs in encoded color before WMO lighting.
        # Secondary MOCV alpha weights layer 0. Neither BLP alpha drives this blend.
        color = custom('Wrath WMO composite layers', unreal.CustomMaterialOutputType.CMOT_FLOAT3,
                       Layer0=(texture, 'RGB'), Layer1=(secondary, 'RGB'), Weight=(weight, ''))
        color.set_editor_property('code', '''float3 base = saturate(Layer0);
float3 layer = saturate(Layer1);
float3 baseEncoded = lerp(12.92 * base, 1.055 * pow(base, 1.0 / 2.4) - 0.055, step(0.0031308, base));
float3 layerEncoded = lerp(12.92 * layer, 1.055 * pow(layer, 1.0 / 2.4) - 0.055, step(0.0031308, layer));
float3 blended = lerp(layerEncoded, baseEncoded, Weight);
return lerp(blended / 12.92, pow((blended + 0.055) / 1.055, 2.4), step(0.04045, blended));''')
        surface_rgb = (color, '')

        alpha = node(unreal.MaterialExpressionLinearInterpolate)
        connect(secondary, 'A', alpha, 'A')
        connect(texture, 'A', alpha, 'B')
        connect(weight, '', alpha, 'Alpha')
        surface_alpha = (alpha, '')

    vertex = node(unreal.MaterialExpressionVertexColor)
    ambient = node(unreal.MaterialExpressionVectorParameter)
    ambient.set_editor_property('parameter_name', 'WmoAmbient')
    ambient.set_editor_property('default_value', unreal.LinearColor(0, 0, 0, 1))
    twice = node(unreal.MaterialExpressionConstant)
    twice.set_editor_property('r', 2.0)
    vertex_light = node(unreal.MaterialExpressionMultiply)
    connect(vertex, '', vertex_light, 'A')
    connect(twice, '', vertex_light, 'B')

    # Preserve the vertex tint used by the Unreal-lit side of portals.
    ambient_in_vertex = scalar('AmbientInVertexTint', 0)
    tint_ambient = node(unreal.MaterialExpressionMultiply)
    connect(ambient, '', tint_ambient, 'A')
    connect(ambient_in_vertex, '', tint_ambient, 'B')
    vertex_tint = node(unreal.MaterialExpressionAdd)
    connect(vertex_light, '', vertex_tint, 'A')
    connect(tint_ambient, '', vertex_tint, 'B')
    clamped_tint = node(unreal.MaterialExpressionSaturate)
    connect(vertex_tint, '', clamped_tint, '')
    interpolated_tint = node(unreal.MaterialExpressionVertexInterpolator)
    connect(clamped_tint, '', interpolated_tint, '')

    # UnifiedRender saturates MOCV plus vertex ambient in its vertex shader.
    # These values already include the pixel shader's factor of two, so the
    # equivalent vertex ceiling is two. Apply the classic ambient separately.
    clamped_baked = node(unreal.MaterialExpressionMin)
    connect(vertex_tint, '', clamped_baked, 'A')
    connect(twice, '', clamped_baked, 'B')
    interpolated_baked = node(unreal.MaterialExpressionVertexInterpolator)
    connect(clamped_baked, '', interpolated_baked, '')
    ambient_in_pixel = node(unreal.MaterialExpressionOneMinus)
    connect(ambient_in_vertex, '', ambient_in_pixel, '')
    pixel_ambient = node(unreal.MaterialExpressionMultiply)
    connect(ambient, '', pixel_ambient, 'A')
    connect(ambient_in_pixel, '', pixel_ambient, 'B')
    baked = node(unreal.MaterialExpressionAdd)
    connect(interpolated_baked, '', baked, 'A')
    connect(pixel_ambient, '', baked, 'B')
    white = node(unreal.MaterialExpressionConstant3Vector)
    white.set_editor_property('constant', unreal.LinearColor(1, 1, 1, 1))
    strength = scalar('BakedLightStrength', 0)
    outdoor = node(unreal.MaterialExpressionLinearInterpolate)
    connect(white, '', outdoor, 'A')
    connect(vertex, 'A', outdoor, 'B')
    connect(strength, '', outdoor, 'Alpha')
    unlit = scalar('Unlit', 0)
    lit = node(unreal.MaterialExpressionOneMinus)
    connect(unlit, '', lit, 'Input')
    weight = node(unreal.MaterialExpressionMultiply)
    connect(lit, '', weight, 'A')
    connect(outdoor, '', weight, 'B')
    tint = node(unreal.MaterialExpressionLinearInterpolate)
    connect(white, '', tint, 'A')
    connect(interpolated_tint, '', tint, 'B')
    connect(strength, '', tint, 'Alpha')
    surface = node(unreal.MaterialExpressionMultiply)
    connect(*surface_rgb, surface, 'A')
    connect(tint, '', surface, 'B')
    base = node(unreal.MaterialExpressionMultiply)
    connect(surface, '', base, 'A')
    connect(weight, '', base, 'B')
    editing.connect_material_property(base, '', unreal.MaterialProperty.MP_BASE_COLOR)

    # WMO batches declare opacity and backface culling independently of texture alpha.
    # Keep both modes in this cookable material for runtime per-batch instances.
    coverage = node(unreal.MaterialExpressionLinearInterpolate)
    opaque = node(unreal.MaterialExpressionConstant)
    opaque.set_editor_property('r', 1.0)
    connect(opaque, '', coverage, 'A')
    connect(*surface_alpha, coverage, 'B')
    connect(scalar('UseTextureAlpha', 0), '', coverage, 'Alpha')
    front_face = node(unreal.MaterialExpressionSaturate)
    connect(node(unreal.MaterialExpressionTwoSidedSign), '', front_face, 'Input')
    face_coverage = node(unreal.MaterialExpressionMax)
    connect(front_face, '', face_coverage, 'A')
    connect(scalar('ShowBackfaces', 0), '', face_coverage, 'B')
    opacity = node(unreal.MaterialExpressionMultiply)
    connect(coverage, '', opacity, 'A')
    connect(face_coverage, '', opacity, 'B')
    editing.connect_material_property(opacity, '', unreal.MaterialProperty.MP_OPACITY_MASK)
    interior = node(unreal.MaterialExpressionOneMinus)
    connect(outdoor, '', interior, 'Input')
    # Wrath clamps the product of interpolated light and encoded texture RGB.
    # Convert the shaded result to linear before handing it to Unreal's output.
    local = node(unreal.MaterialExpressionCustom)
    local.set_editor_property('description', 'Legacy interior texture modulation')
    local.set_editor_property('output_type', unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    inputs = []
    for name in ('SurfaceRGB', 'BakedRGB'):
        entry = unreal.CustomInput()
        entry.set_editor_property('input_name', name)
        inputs.append(entry)
    local.set_editor_property('inputs', inputs)
    local.set_editor_property('code', '''float3 linearRGB = saturate(SurfaceRGB);
    float3 encoded = lerp(12.92 * linearRGB, 1.055 * pow(linearRGB, 1.0 / 2.4) - 0.055, step(0.0031308, linearRGB));
    float3 shaded = saturate(encoded * BakedRGB);
    return lerp(shaded / 12.92, pow((shaded + 0.055) / 1.055, 2.4), step(0.04045, shaded));''')
    connect(*surface_rgb, local, 'SurfaceRGB')
    connect(baked, '', local, 'BakedRGB')
    interior_fill = node(unreal.MaterialExpressionMultiply)
    connect(local, '', interior_fill, 'A')
    connect(interior, '', interior_fill, 'B')
    # MapObjUDiffuse_T1 adds vertex light to daylight on unified exterior
    # batches. Black MOCV means no extra light there, not a black albedo.
    # The renderer sets BakedLightStrength to zero for these batches, leaving
    # the base texture lit by the environment and adding the MOCV once here.
    exterior_fill = node(unreal.MaterialExpressionMultiply)
    connect(local, '', exterior_fill, 'A')
    connect(scalar('UnifiedExterior', 0), '', exterior_fill, 'B')
    add_light = node(unreal.MaterialExpressionAdd)
    connect(interior_fill, '', add_light, 'A')
    connect(exterior_fill, '', add_light, 'B')
    fill = node(unreal.MaterialExpressionLinearInterpolate)
    connect(add_light, '', fill, 'A')
    connect(*surface_rgb, fill, 'B')
    connect(unlit, '', fill, 'Alpha')
    highlight = node(unreal.MaterialExpressionVectorParameter)
    highlight.set_editor_property('parameter_name', 'ObjectHighlight')
    highlight.set_editor_property('default_value', unreal.LinearColor(0, 0, 0, 0))
    hover = node(unreal.MaterialExpressionMultiply)
    connect(*surface_rgb, hover, 'A')
    connect(highlight, '', hover, 'B')
    emissive = node(unreal.MaterialExpressionAdd)
    if environment:
        fill = environment_fill(texture, fill, interior, lit)
    connect(fill, '', emissive, 'A')
    connect(hover, '', emissive, 'B')
    editing.connect_material_property(emissive, '', unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    editing.connect_material_property(scalar('Roughness', .9), '', unreal.MaterialProperty.MP_ROUGHNESS)
    editing.connect_material_property(scalar('Specular', .05), '', unreal.MaterialProperty.MP_SPECULAR)
    editing.layout_material_expressions(asset)
    editing.recompile_material(asset)
    if not unreal.EditorAssetLibrary.save_loaded_asset(asset):
        raise RuntimeError('Cannot save ' + path)
    unreal.log('WORLD_LIGHTING_MATERIAL_SAVED: ' + path)


build('M_WowWmo')
build('M_WowWmoEnvironment', environment=True)
build('M_WowWmoComposite', composite=True)
