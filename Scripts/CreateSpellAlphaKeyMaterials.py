"""Generate only the three persistent spell alpha-key parents in a staged project."""
import unreal

EDIT = unreal.MaterialEditingLibrary
KEY = 224.0 / 255.0
FOLDER = '/Game/Materials'


def build(name, masked, no_depth_test=False):
    path = f'{FOLDER}/{name}'
    asset = unreal.load_asset(path) if unreal.EditorAssetLibrary.does_asset_exist(path) else None
    if asset is None:
        asset = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
            name, FOLDER, unreal.Material, unreal.MaterialFactoryNew())
    if asset is None:
        raise RuntimeError(f'Could not create {path}')
    EDIT.delete_all_material_expressions(asset)
    asset.set_editor_property('material_domain', unreal.MaterialDomain.MD_SURFACE)
    asset.set_editor_property('shading_model', unreal.MaterialShadingModel.MSM_UNLIT)
    asset.set_editor_property('blend_mode', unreal.BlendMode.BLEND_MASKED if masked else unreal.BlendMode.BLEND_TRANSLUCENT)
    asset.set_editor_property('two_sided', True)
    if masked:
        asset.set_editor_property('opacity_mask_clip_value', KEY)
    else:
        asset.set_editor_property('translucency_pass', unreal.MaterialTranslucencyPass.MTP_BEFORE_DOF)
        asset.set_editor_property('disable_depth_test', no_depth_test)

    def node(kind):
        return EDIT.create_material_expression(asset, kind)

    def link(source, output, target, pin):
        names = list(EDIT.get_material_expression_input_names(target))
        actual = names[0] if pin not in names and len(names) == 1 else pin
        if not EDIT.connect_material_expressions(source, output, target, actual):
            raise RuntimeError(f'{path} input {pin}')

    def prop(source, target):
        if not EDIT.connect_material_property(source, '', target):
            raise RuntimeError(f'{path} material property {target}')

    def scalar(parameter, default):
        result = node(unreal.MaterialExpressionScalarParameter)
        result.set_editor_property('parameter_name', parameter)
        result.set_editor_property('default_value', default)
        return result

    texture = node(unreal.MaterialExpressionTextureSampleParameter2D)
    texture.set_editor_property('parameter_name', 'ParticleTexture')
    texture.set_editor_property('texture', unreal.load_asset('/Engine/EngineResources/WhiteSquareTexture'))
    color = node(unreal.MaterialExpressionMultiply)
    link(texture, 'RGB', color, 'A')
    link(node(unreal.MaterialExpressionVertexColor), '', color, 'B')
    prop(color, unreal.MaterialProperty.MP_EMISSIVE_COLOR)

    front = node(unreal.MaterialExpressionSaturate)
    link(node(unreal.MaterialExpressionTwoSidedSign), '', front, 'Input')
    face = node(unreal.MaterialExpressionMax)
    link(front, '', face, 'A')
    link(scalar('ShowBackfaces', 1), '', face, 'B')
    coverage = node(unreal.MaterialExpressionMultiply)
    link(texture, 'A', coverage, 'A')
    link(face, '', coverage, 'B')
    if masked:
        prop(coverage, unreal.MaterialProperty.MP_OPACITY_MASK)
    else:
        test = node(unreal.MaterialExpressionCustom)
        test.set_editor_property('output_type', unreal.CustomMaterialOutputType.CMOT_FLOAT1)
        # Both source alpha and reference include A in the original test.
        # Test texture coverage first, then apply A only to the blend weight.
        test.set_editor_property('code', '''
clip(Coverage - (224.0 / 255.0));
// Some full-alpha layers need cutout coverage without depth writes.
return Alpha >= 0.99998999 && AlwaysBlend < 0.5 ? 1.0 : Coverage * Alpha;
''')
        inputs = []
        for key in ('Coverage', 'Alpha', 'AlwaysBlend'):
            entry = unreal.CustomInput()
            entry.set_editor_property('input_name', key)
            inputs.append(entry)
        test.set_editor_property('inputs', inputs)
        link(coverage, '', test, 'Coverage')
        link(scalar('ElementAlpha', 1), '', test, 'Alpha')
        link(scalar('AlwaysBlend', 0), '', test, 'AlwaysBlend')
        prop(test, unreal.MaterialProperty.MP_OPACITY)
    EDIT.layout_material_expressions(asset)
    EDIT.recompile_material(asset)
    if not unreal.EditorAssetLibrary.save_loaded_asset(asset):
        raise RuntimeError(f'Could not save {path}')
    unreal.log(f'SPELL_ALPHA_KEY_MATERIAL_SAVED: {path}')


build('M_WowSpellAlphaKey', masked=True)
build('M_WowSpellAlphaKeyFade', masked=False)
build('M_WowSpellAlphaKeyNoDepth', masked=False, no_depth_test=True)
