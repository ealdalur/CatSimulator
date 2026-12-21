import unreal
MEL = unreal.MaterialEditingLibrary
for p in ["/Game/Characters/Cats/Cheezit/Materials/Mat_Coat_cheezit", "/Game/Characters/Cats/Cheezit/Materials/Mat_Eye_cheezit"]:
    m = unreal.load_asset(p)
    unreal.log("SRC %s used=%s" % (p, [t.get_path_name() for t in MEL.get_used_textures(m)]))
    unreal.log("SRC tex params %s" % (list(MEL.get_texture_parameter_names(m)) if hasattr(MEL, "get_texture_parameter_names") else "?"))
    try:
        unreal.log("SRC vec params %s scalar %s" % (list(MEL.get_vector_parameter_names(m)), list(MEL.get_scalar_parameter_names(m))))
    except Exception as e:
        unreal.log("SRC err %s" % e)
    try:
        n = MEL.get_num_material_expressions(m)
        unreal.log("SRC num expr %d" % n)
    except Exception as e:
        unreal.log("SRC err2 %s" % e)
    for prop in [unreal.MaterialProperty.MP_BASE_COLOR, unreal.MaterialProperty.MP_NORMAL, unreal.MaterialProperty.MP_ROUGHNESS]:
        e = MEL.get_material_property_input_node(m, prop)
        unreal.log("SRC input %s -> %s" % (prop, e.get_class().get_name() if e else None))
        if e:
            for i in MEL.get_inputs_for_material_expression(m, e):
                unreal.log("SRC    in %s" % (i.get_class().get_name() if i else None))
                if i and isinstance(i, unreal.MaterialExpressionTextureBase):
                    unreal.log("SRC      tex %s" % i.get_editor_property("texture"))
for p in unreal.EditorAssetLibrary.list_assets("/Game/Characters/Cats/Cheezit/Textures", recursive=True):
    t = unreal.load_asset(p)
    unreal.log("SRC texture %s srgb=%s size=%s" % (p, t.get_editor_property("srgb"), (t.blueprint_get_size_x(), t.blueprint_get_size_y())))
