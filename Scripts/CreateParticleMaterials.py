"""Cookable unlit M2 particle and creature effects; textures stay in the user's MPQs."""
import unreal

edit = unreal.MaterialEditingLibrary
creature_only = '-WowCreatureMaterialsOnly' in unreal.SystemLibrary.get_command_line().split()
materials = [('M_WowCreatureAdd', unreal.BlendMode.BLEND_ADDITIVE),
             ('M_WowCreatureModulate', unreal.BlendMode.BLEND_MODULATE)]
if not creature_only:
    materials += [('M_WowParticleAlpha', unreal.BlendMode.BLEND_TRANSLUCENT),
                  ('M_WowParticleAdd', unreal.BlendMode.BLEND_ADDITIVE)]
for name, blend in materials:
    path = '/Game/Materials/' + name
    asset = unreal.load_asset(path)
    if asset is None:
        asset = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
            name, '/Game/Materials', unreal.Material, unreal.MaterialFactoryNew())
    edit.delete_all_material_expressions(asset)
    asset.set_editor_property('material_domain', unreal.MaterialDomain.MD_SURFACE)
    asset.set_editor_property('shading_model', unreal.MaterialShadingModel.MSM_UNLIT)
    asset.set_editor_property('blend_mode', blend)
    asset.set_editor_property('two_sided', True)

    def node(kind):
        return edit.create_material_expression(asset, kind)

    def link(source, output, target, pin):
        if not edit.connect_material_expressions(source, output, target, pin):
            raise RuntimeError('Cannot connect ' + name + ': ' + pin)

    texture = node(unreal.MaterialExpressionTextureSampleParameter2D)
    texture.set_editor_property('parameter_name', 'ParticleTexture')
    texture.set_editor_property('texture', unreal.load_asset('/Engine/EngineResources/WhiteSquareTexture'))
    creature = name.startswith('M_WowCreature')
    if creature:
        display_opacity = node(unreal.MaterialExpressionScalarParameter)
        display_opacity.set_editor_property('parameter_name', 'WowDisplayOpacity')
        display_opacity.set_editor_property('default_value', 1)
        asset.set_editor_property('used_with_skeletal_mesh', True)
        uv = node(unreal.MaterialExpressionTextureCoordinate)
        reflection = node(unreal.MaterialExpressionReflectionVectorWS)
        view_reflection = node(unreal.MaterialExpressionTransform)
        view_reflection.set_editor_property('transform_source_type', unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_WORLD)
        view_reflection.set_editor_property('transform_type', unreal.MaterialVectorCoordTransform.TRANSFORM_VIEW)
        link(reflection, '', view_reflection, '')
        sphere_uv = node(unreal.MaterialExpressionCustom)
        sphere_uv.set_editor_property('output_type', unreal.CustomMaterialOutputType.CMOT_FLOAT2)
        sphere_uv.set_editor_property('code', 'return .5 + float2(R.x, -R.y) * (.5 * rsqrt(max(.0001, 2 + 2 * R.z)));')
        reflection_input = unreal.CustomInput()
        reflection_input.set_editor_property('input_name', 'R')
        sphere_uv.set_editor_property('inputs', [reflection_input])
        link(view_reflection, '', sphere_uv, 'R')
        sphere_map = node(unreal.MaterialExpressionScalarParameter)
        sphere_map.set_editor_property('parameter_name', 'SphereMap')
        sphere_map.set_editor_property('default_value', 0)
        coords = node(unreal.MaterialExpressionLinearInterpolate)
        link(uv, '', coords, 'A')
        link(sphere_uv, '', coords, 'B')
        link(sphere_map, '', coords, 'Alpha')
        link(coords, '', texture, 'UVs')
    vertex = node(unreal.MaterialExpressionVertexColor)
    color = node(unreal.MaterialExpressionMultiply)
    link(texture, 'RGB', color, 'A')
    link(vertex, '', color, 'B')
    if blend == unreal.BlendMode.BLEND_MODULATE:
        asset.set_editor_property('translucency_pass', unreal.MaterialTranslucencyPass.MTP_BEFORE_DOF)
        gain = node(unreal.MaterialExpressionScalarParameter)
        gain.set_editor_property('parameter_name', 'ModulationGain')
        gain.set_editor_property('default_value', 1)
        modulated = node(unreal.MaterialExpressionMultiply)
        link(color, '', modulated, 'A')
        link(gain, '', modulated, 'B')
        neutral = node(unreal.MaterialExpressionConstant)
        neutral.set_editor_property('r', 1)
        color = node(unreal.MaterialExpressionLinearInterpolate)
        link(neutral, '', color, 'A')
        link(modulated, '', color, 'B')
        link(display_opacity, '', color, 'Alpha')
    edit.connect_material_property(color, '', unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    opaque = node(unreal.MaterialExpressionConstant)
    opaque.set_editor_property('r', 1)
    ignore = node(unreal.MaterialExpressionScalarParameter)
    ignore.set_editor_property('parameter_name', 'IgnoreAlpha')
    ignore.set_editor_property('default_value', 0)
    texture_alpha = node(unreal.MaterialExpressionLinearInterpolate)
    link(texture, 'A', texture_alpha, 'A')
    link(opaque, '', texture_alpha, 'B')
    link(ignore, '', texture_alpha, 'Alpha')
    opacity = node(unreal.MaterialExpressionMultiply)
    link(texture_alpha, '', opacity, 'A')
    link(vertex, 'A', opacity, 'B')
    if blend != unreal.BlendMode.BLEND_MODULATE:
        if creature:
            visible_opacity = node(unreal.MaterialExpressionMultiply)
            link(opacity, '', visible_opacity, 'A')
            link(display_opacity, '', visible_opacity, 'B')
            opacity = visible_opacity
        edit.connect_material_property(opacity, '', unreal.MaterialProperty.MP_OPACITY)
    edit.layout_material_expressions(asset)
    edit.recompile_material(asset)
    if not unreal.EditorAssetLibrary.save_loaded_asset(asset):
        raise RuntimeError('Cannot save ' + path)
    unreal.log('PARTICLE_MATERIAL_SAVED: ' + path)
