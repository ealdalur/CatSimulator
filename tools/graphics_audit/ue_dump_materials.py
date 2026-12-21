# Diagnostic: dump parameters of material instances under the given content paths (CATSIM_DUMP=path;path)
import os, unreal
paths = os.environ.get("CATSIM_DUMP", "/Game/Characters/Cats").split(";")
MEL = unreal.MaterialEditingLibrary
for root in paths:
    for p in unreal.EditorAssetLibrary.list_assets(root, recursive=True, include_folder=False):
        a = unreal.load_asset(p)
        if not isinstance(a, unreal.MaterialInterface):
            continue
        parent = a.get_editor_property("parent").get_path_name() if isinstance(a, unreal.MaterialInstance) and a.get_editor_property("parent") else "-"
        out = ["MATDUMP %s (%s) parent=%s" % (p, a.get_class().get_name(), parent)]
        if isinstance(a, unreal.MaterialInstanceConstant):
            for n in MEL.get_texture_parameter_names(a):
                t = MEL.get_material_instance_texture_parameter_value(a, n)
                out.append("   tex %s = %s" % (n, t.get_path_name() if t else None))
            for n in MEL.get_vector_parameter_names(a):
                out.append("   vec %s = %s" % (n, MEL.get_material_instance_vector_parameter_value(a, n)))
            for n in MEL.get_scalar_parameter_names(a):
                out.append("   scl %s = %s" % (n, MEL.get_material_instance_scalar_parameter_value(a, n)))
            for n in MEL.get_static_switch_parameter_names(a):
                out.append("   sw  %s = %s" % (n, MEL.get_material_instance_static_switch_parameter_value(a, n)))
        unreal.log("\n".join(out))
