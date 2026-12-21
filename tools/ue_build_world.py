"""
Cat Simulator - Unreal Editor Python world builder (UE 5.9).

Run from the repository root (paths are resolved relative to this file, never hard-coded):

    <UE>/Engine/Binaries/Win64/UnrealEditor-Cmd.exe UnrealCatSim/CatSimulator.uproject ^
        -run=pythonscript -script="<repo>/tools/ue_build_world.py" -unattended -nosplash -nullrhi

Optional environment variables:
    CATSIM_STEPS     comma list of: materials,cats,world,collision,level   (default: all)
    CATSIM_REIMPORT  1 = re-import GLBs even if the assets already exist   (default: 0)

What it does (spec Phase 3):
    * Interchange glTF imports: the 3 cats (shared 31-bone skeleton, 27 clips) into
      /Game/Characters/Cats/{Cheezit,Oreo,Tokoyami}/, hero shell / furniture / glass, doors, props,
      neighbourhood chunks + instanced kits + vehicles, grass tuft, sky EXR (long-lat TextureCube).
    * Verifies coordinate alignment (< 0.5 UU against the exporter manifests) and cat forward/paw contact.
    * Hand-tuned path-traced materials (ThinTranslucent glass, frosted glass, SingleLayerWater pool,
      TwoSidedFoliage shower curtain, Cloth / Specular 0.12 cat coats, ClearCoat eyes, ISM car paint,
      WPO grass bending via MPC_CatWorld, landing ring, fur tufts, sky dome) + physical materials.
    * Collision: CTF_UseComplexAsSimple on architecture / furniture / doors / neighbourhood, convex hulls on props.
    * Assembles /Game/Maps/MainHouse7931: sun + sky light + sky dome, post-process exposure calibrated to the
      Blender cameras, audio reverb volumes, nav bounds, doors, props, eggs, cats, Roborock, grass, ISM groups,
      the 25 manifest cameras, then saves everything.
Source assets in ./Models are only read.
"""
import json
import math
import os
import re
import shutil
import time

import unreal

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
PROJ = os.path.join(REPO, "UnrealCatSim")
RAW = os.path.join(PROJ, "RawImports")
MAN = os.path.join(RAW, "Manifests")
CATS_SRC = os.path.join(REPO, "Models", "Cats")
DATA_DIR = os.path.join(PROJ, "Content", "Data")
LOG_DIR = os.path.join(HERE, "logs")
MAP = "/Game/Maps/MainHouse7931"

STEPS = set(s.strip() for s in os.environ.get("CATSIM_STEPS", "materials,cats,world,collision,level").split(",") if s.strip())
REIMPORT = os.environ.get("CATSIM_REIMPORT", "0") == "1"

SUN_LUX = 80000.0
# Blender-unit radiance the Glass_Frosted windows add as emissive (Cycles reference ~0.86 minus what transmits)
FROST_DAYLIGHT_GLOW = 0.65
LUMEN_DIFFUSE_COLOR_BOOST = 1.5
AE_HEADROOM_EV = 2.0  # gameplay auto-exposure may brighten dark rooms this far beyond the darkest Blender camera
AE_SPEED_SCALE = 2.0  # gameplay auto-exposure adaptation speed (x the original 2.8 up / 2.2 down EV/s)
REPORT = {"steps": sorted(STEPS), "warnings": [], "alignment": {}, "counts": {}}

EAL = unreal.EditorAssetLibrary
LIB = unreal.CatEditorLibrary
ASSET_TOOLS = unreal.AssetToolsHelpers.get_asset_tools()


def log(*a):
    unreal.log_warning("[CatBuild] " + " ".join(str(x) for x in a))


def warn(msg):
    REPORT["warnings"].append(msg)
    log("WARN", msg)


def load_manifest(name):
    with open(os.path.join(MAN, name), "r", encoding="utf-8") as f:
        return json.load(f)


def v3(a):
    return unreal.Vector(float(a[0]), float(a[1]), float(a[2]))


def srgb_to_linear(c):
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


# ------------------------------------------------------------------------------------------------
# Generic property helpers (tolerant to small API drift between engine versions)
# ------------------------------------------------------------------------------------------------
def setp(obj, name, value):
    try:
        obj.set_editor_property(name, value)
        return True
    except Exception as e:  # noqa: BLE001 - log and continue: missing property on this engine build
        warn("set %s.%s failed: %s" % (type(obj).__name__, name, e))
        return False


def set_enum(obj, name, *keywords):
    """Set an enum property to the first member whose name contains all keywords (case-insensitive)."""
    try:
        cur = obj.get_editor_property(name)
    except Exception as e:  # noqa: BLE001
        warn("enum %s.%s missing: %s" % (type(obj).__name__, name, e))
        return False
    et = type(cur)
    for member in dir(et):
        if member.startswith("_"):
            continue
        up = member.upper()
        if all(k.upper() in up for k in keywords):
            try:
                obj.set_editor_property(name, getattr(et, member))
                return True
            except Exception:  # noqa: BLE001
                continue
    warn("enum %s.%s: no member matching %s" % (type(obj).__name__, name, keywords))
    return False


# ------------------------------------------------------------------------------------------------
# Interchange import
# ------------------------------------------------------------------------------------------------
_PIPELINES = []  # keep transient pipeline objects alive while importing


def make_pipeline(kind, skeleton=None):
    p = unreal.InterchangeGenericAssetsPipeline()
    _PIPELINES.append(p)
    setp(p, "use_source_name_for_asset", True)
    setp(p, "asset_type_sub_folders", True)
    common = p.get_editor_property("common_meshes_properties")
    mesh = p.get_editor_property("mesh_pipeline")
    anim = p.get_editor_property("animation_pipeline")
    mat = p.get_editor_property("material_pipeline")
    tex = mat.get_editor_property("texture_pipeline")
    skc = p.get_editor_property("common_skeletal_meshes_and_animations_properties")
    setp(mat, "import_materials", kind != "sky")
    setp(tex, "import_textures", True)
    setp(tex, "allow_non_power_of_two", True)
    setp(mesh, "build_nanite", False)              # RT/PT geometry must match the raster geometry exactly
    setp(mesh, "generate_lightmap_u_vs", False)    # zero-bake project
    setp(mesh, "collision", False)                 # collision is configured explicitly below
    setp(common, "recompute_normals", False)
    setp(common, "recompute_tangents", False)
    setp(common, "use_mikk_t_space", True)
    # world-space box mappings are baked into UV0 by the exporter: half-float UVs would quantise them
    setp(common, "use_full_precision_u_vs", True)
    setp(common, "use_high_precision_tangent_basis", True)
    if kind == "cat":
        set_enum(common, "force_all_mesh_as_type", "NONE")
        setp(mesh, "import_skeletal_meshes", True)
        setp(mesh, "import_static_meshes", False)
        setp(mesh, "import_morph_targets", True)
        setp(mesh, "create_physics_asset", False)
        setp(anim, "import_animations", True)
        setp(skc, "use_t0_as_ref_pose", False)
        if skeleton is not None:
            setp(skc, "skeleton", skeleton)
    elif kind == "sky":
        setp(mesh, "import_static_meshes", False)
        setp(mesh, "import_skeletal_meshes", False)
        setp(anim, "import_animations", False)
        setp(tex, "detect_long_lat_cubemap", True)
        setp(tex, "file_extensions_to_import_as_long_lat_cubemap", ["exr", "hdr"])
    else:
        set_enum(common, "force_all_mesh_as_type", "STATIC")
        setp(mesh, "import_static_meshes", True)
        setp(mesh, "import_skeletal_meshes", False)
        setp(anim, "import_animations", False)
        set_enum(mesh, "combine_static_meshes_behavior", "NO") or set_enum(mesh, "combine_static_meshes_behavior", "NEVER")
    return p


def interchange_import(src, dest, kind, skeleton=None):
    if not os.path.isfile(src):
        warn("missing source %s" % src)
        return []
    t0 = time.time()
    p = make_pipeline(kind, skeleton)
    params = unreal.ImportAssetParameters()
    params.set_editor_property("is_automated", True)
    params.set_editor_property("replace_existing", True)
    params.set_editor_property("override_pipelines", [unreal.SoftObjectPath(p.get_path_name())])
    mgr = unreal.InterchangeManager.get_interchange_manager_scripted()
    sd = unreal.InterchangeManager.create_source_data(src)
    ok = mgr.import_asset(dest, sd, params)
    try:
        mgr.wait_until_all_tasks_done(False)  # arg is bCancel: True would cancel later imports
    except Exception as e:  # noqa: BLE001
        warn("wait_until_all_tasks_done: %s" % e)
    assets = EAL.list_assets(dest, recursive=True, include_folder=False)
    log("imported", os.path.relpath(src, REPO), "->", dest, "ok=%s" % ok, "%d assets" % len(assets), "%.1fs" % (time.time() - t0))
    return assets


def assets_in(folder, cls=None):
    out = []
    if not EAL.does_directory_exist(folder):
        return out
    for path in EAL.list_assets(folder, recursive=True, include_folder=False):
        a = EAL.load_asset(path)
        if a is not None and (cls is None or isinstance(a, cls)):
            out.append(a)
    return out


def strip_prefix(name):
    for pre in ("SM_", "SK_", "MI_", "M_", "T_"):
        if name.startswith(pre):
            return name[len(pre):]
    return name


def mesh_map(folder):
    return {strip_prefix(m.get_name()): m for m in assets_in(folder, unreal.StaticMesh)}


IMPORT_SOURCES = {}  # content folder -> GLB it was imported from (glTF factors for the FabricSheen instances)


def ensure_import(src, dest, kind, skeleton=None):
    IMPORT_SOURCES[dest] = src
    if REIMPORT or not EAL.does_directory_exist(dest) or not EAL.list_assets(dest, recursive=True, include_folder=False):
        if REIMPORT:
            # Interchange's replace_existing refreshes meshes and textures but keeps an existing UMaterial, so a
            # reimport silently kept materials from older exports (stale KHR_texture_transform scales on top of
            # the baked UVs, pre-fix sheen/clearcoat). Drop the generated materials so they are rebuilt.
            # Meshes go too: the exporter's chunking changes, and chunks absent from the new GLB would linger.
            for sub in ("/Materials", "/StaticMeshes"):
                d = dest + sub
                if EAL.does_directory_exist(d):
                    n = len(EAL.list_assets(d, recursive=True, include_folder=False))
                    EAL.delete_directory(d)
                    log("  reimport: dropped %d stale Interchange assets in %s" % (n, d))
        interchange_import(src, dest, kind, skeleton)


def save_all():
    try:
        LIB.save_all_dirty()
    except Exception:  # noqa: BLE001
        EAL.save_directory("/Game", only_if_is_dirty=True, recursive=True)


# ------------------------------------------------------------------------------------------------
# Step: master materials, MPC, physical materials
# ------------------------------------------------------------------------------------------------
MK = unreal.CatMasterMaterial
MASTERS = {
    "glass": ("/Game/Materials/M_WindowGlass_Clear", MK.WINDOW_GLASS_CLEAR),
    "frosted": ("/Game/Materials/M_Glass_Frosted", MK.GLASS_FROSTED),
    "frosted_pt": ("/Game/Materials/M_FrostedPane_PT", MK.FROSTED_PANE_PT),
    "water": ("/Game/Materials/M_PoolWater", MK.POOL_WATER),
    "foliage": ("/Game/Materials/M_TwoSidedFoliage", MK.FOLIAGE_CURTAIN),
    "cloth": ("/Game/Materials/M_CatCoat_Cloth", MK.CAT_COAT_CLOTH),
    "coatspec": ("/Game/Materials/M_CatCoat_Specular", MK.CAT_COAT_SPECULAR),
    "eye": ("/Game/Materials/M_CatEye", MK.CAT_EYE),
    "paint": ("/Game/Materials/M_VehiclePaint", MK.VEHICLE_PAINT),
    "grass": ("/Game/Materials/M_GrassTuft_Master", MK.GRASS_TUFT),
    "ring": ("/Game/UI/M_LandingRing", MK.LANDING_RING),
    "tuft": ("/Game/FX/M_FurTuft", MK.FUR_TUFT),
    "opaque": ("/Game/Materials/M_OpaqueTextured", MK.OPAQUE_TEXTURED),
    "fabric": ("/Game/Materials/M_FabricSheen", MK.FABRIC_SHEEN),
    "sky": ("/Game/Materials/M_SkyDome", MK.SKY_DOME),
    "viewxf": ("/Game/PostProcess/M_CatViewTransform", MK.VIEW_TRANSFORM),
}
PHYS = ["WoodLVP", "Tile", "Quartz", "RugPlush", "LawnGrass", "Concrete", "Fabric", "Metal"]
PHYS_KEYWORDS = [
    ("LawnGrass", ("grass", "lawn", "turf")),
    ("RugPlush", ("rug", "carpet", "mat_bath", "doormat")),
    ("Quartz", ("quartz", "countertop", "counter", "marble", "granite")),
    ("Tile", ("tile", "ceramic", "porcelain", "grout", "shower_floor")),
    ("WoodLVP", ("floor", "lvp", "wood", "oak", "walnut", "plank", "stair", "tread", "deck")),
    ("Fabric", ("fabric", "linen", "cushion", "sofa", "sectional", "duvet", "pillow", "blanket", "bed", "uphol", "velvet", "couch")),
    ("Metal", ("metal", "steel", "alum", "chrome", "iron", "brass", "nickel", "car", "paint")),
    ("Concrete", ("concrete", "stucco", "driveway", "paver", "asphalt", "road", "sidewalk", "coping", "plaster", "stone", "brick")),
]


def mi_by_path(path):
    return EAL.load_asset(path) if EAL.does_asset_exist(path) else None


VIEW_LUT_DIRS = [os.path.join(RAW, "ViewTransform"), os.path.join(PROJ, "GraphicsAudit", "ViewTransform")]


def build_view_transform(master):
    """Game tonemapper = the source scene's view transform (AgX + look) via the exporter's baked LUT."""
    MEL = unreal.MaterialEditingLibrary
    src = next((d for d in VIEW_LUT_DIRS if os.path.isfile(os.path.join(d, "view_lut.png"))), None)
    if src is None:
        warn("no view_lut.png (run the exporter 'sky' step); keeping UE's filmic tonemapper")
        return None
    meta = json.load(open(os.path.join(src, "view_lut.json")))
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", os.path.join(src, "view_lut.png"))
    task.set_editor_property("destination_path", "/Game/PostProcess")
    task.set_editor_property("destination_name", "T_CatViewLUT")
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", False)
    ASSET_TOOLS.import_asset_tasks([task])
    tex = mi_by_path("/Game/PostProcess/T_CatViewLUT")
    if tex is None:
        found = [a for a in assets_in("/Game/PostProcess", unreal.Texture2D)]
        tex = found[0] if found else None
    if tex is None:
        warn("view LUT import failed")
        return None
    setp(tex, "srgb", False)
    setp(tex, "compression_settings", unreal.TextureCompressionSettings.TC_HDR)
    setp(tex, "mip_gen_settings", unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS)
    setp(tex, "lod_group", unreal.TextureGroup.TEXTUREGROUP_COLOR_LOOKUP_TABLE)
    setp(tex, "filter", unreal.TextureFilter.TF_BILINEAR)
    setp(tex, "address_x", unreal.TextureAddress.TA_CLAMP)
    setp(tex, "address_y", unreal.TextureAddress.TA_CLAMP)
    setp(tex, "never_stream", True)
    EAL.save_loaded_asset(tex)
    mi = LIB.make_instance_from(None, master, "/Game/PostProcess/MI_CatViewTransform")
    MEL.set_material_instance_texture_parameter_value(mi, "ViewLUT", tex)
    MEL.set_material_instance_scalar_parameter_value(mi, "LutN", float(meta["n"]))
    MEL.set_material_instance_scalar_parameter_value(mi, "MinEV", float(meta["min_ev"]))
    MEL.set_material_instance_scalar_parameter_value(mi, "MaxEV", float(meta["max_ev"]))
    # diagnostic only: CATSIM_VIEWXF_DEBUG=1 makes the game write log2(exposure, pre-exposure, luminance) instead
    MEL.set_material_instance_scalar_parameter_value(mi, "DebugProbe", 1.0 if os.environ.get("CATSIM_VIEWXF_DEBUG") == "1" else 0.0)
    MEL.update_material_instance(mi)
    REPORT["counts"]["view_transform"] = "%s / %s (%d^3 LUT)" % (meta["view_transform"], meta["look"], meta["n"])
    log("view transform:", meta["view_transform"], "/", meta["look"], "LUT", tex.get_path_name())
    return mi


def build_masters():
    mpc = LIB.build_cat_world_mpc("/Game/World/MPC_CatWorld")
    out = {"mpc": mpc}
    for key, (path, kind) in MASTERS.items():
        out[key] = LIB.build_master_material(kind, path, mpc)
    # tuned glass variants
    out["glass_dark"] = LIB.make_instance_from(None, out["glass"], "/Game/Materials/MI_Glass_SmokedTempered")
    unreal.MaterialEditingLibrary.set_material_instance_vector_parameter_value(out["glass_dark"], "TransmittanceColor", unreal.LinearColor(0.45, 0.47, 0.48, 1))
    unreal.MaterialEditingLibrary.set_material_instance_scalar_parameter_value(out["glass_dark"], "Opacity", 0.12)
    out["glass_vehicle"] = LIB.make_instance_from(None, out["glass"], "/Game/Materials/MI_Glass_Vehicle")
    unreal.MaterialEditingLibrary.set_material_instance_vector_parameter_value(out["glass_vehicle"], "TransmittanceColor", unreal.LinearColor(0.32, 0.35, 0.36, 1))
    unreal.MaterialEditingLibrary.set_material_instance_scalar_parameter_value(out["glass_vehicle"], "Opacity", 0.18)
    # Frosted exterior window panes (Glass_Frosted, only on house windows): Cycles' Translucent BSDF makes them a
    # bright daylight-lit sheet from indoors (Cam_20: median radiance 0.86 in Blender units), which neither UE
    # renderer can transmit; the static-lighting stand-in is the master's outward-only DaylightGlow emissive.
    out["frosted_window"] = LIB.make_instance_from(None, out["frosted"], "/Game/Materials/MI_Glass_FrostedWindow")
    MEL = unreal.MaterialEditingLibrary
    k = SUN_LUX / load_manifest("lighting_manifest.json")["sun"]["strength_w_m2"]
    MEL.set_material_instance_scalar_parameter_value(out["frosted_window"], "DaylightGlow", FROST_DAYLIGHT_GLOW * k)
    # Path tracer: the legacy thin-translucent conversion weights the glow by Opacity (0.08 left a clear pane), so
    # camera rays see a full white sheet; bounce and shadow rays still see the 0.08 pane (PathTracerTransmitOpacity),
    # so the glow is not added to the room's lighting (a constant glow lit the Cam_18 bath +1.8 EV).
    MEL.set_material_instance_scalar_parameter_value(out["frosted_window"], "Opacity", 1.0)
    try:
        sb = load_manifest("_hero_layout.json")["shell_bbox"]
        hc = [(sb["min"][i] + sb["max"][i]) * 0.5 for i in range(3)]
        MEL.set_material_instance_vector_parameter_value(out["frosted_window"], "HouseCenter", unreal.LinearColor(hc[0], hc[1], hc[2], 0))
    except Exception as e:  # noqa: BLE001
        warn("frosted window: no shell bbox (%s), default HouseCenter kept" % e)
    for m in ("glass_dark", "glass_vehicle", "frosted_window"):
        unreal.MaterialEditingLibrary.update_material_instance(out[m])
    out["viewxf_mi"] = build_view_transform(out["viewxf"])
    phys = {}
    for n in PHYS:
        path = "/Game/Physics/PM_%s" % n
        pm = mi_by_path(path)
        if pm is None:
            pm = ASSET_TOOLS.create_asset("PM_%s" % n, "/Game/Physics", unreal.PhysicalMaterial, unreal.PhysicalMaterialFactoryNew())
        setp(pm, "friction", 0.9 if n in ("RugPlush", "Fabric", "LawnGrass") else 0.7)
        setp(pm, "restitution", 0.05 if n in ("RugPlush", "Fabric", "LawnGrass") else 0.25)
        phys[n] = pm
    out["phys"] = phys
    save_all()
    log("masters built:", ", ".join(sorted(k for k in out if k not in ("phys",))))
    return out


def load_masters():
    out = {"mpc": mi_by_path("/Game/World/MPC_CatWorld")}
    for key, (path, _kind) in MASTERS.items():
        out[key] = mi_by_path(path)
    out["glass_dark"] = mi_by_path("/Game/Materials/MI_Glass_SmokedTempered")
    out["glass_vehicle"] = mi_by_path("/Game/Materials/MI_Glass_Vehicle")
    out["frosted_window"] = mi_by_path("/Game/Materials/MI_Glass_FrostedWindow")
    out["viewxf_mi"] = mi_by_path("/Game/PostProcess/MI_CatViewTransform")
    out["phys"] = {n: mi_by_path("/Game/Physics/PM_%s" % n) for n in PHYS}
    if any(v is None for k, v in out.items() if k != "phys") or any(v is None for v in out["phys"].values()):
        return build_masters()
    return out


# ------------------------------------------------------------------------------------------------
# Step: cats
# ------------------------------------------------------------------------------------------------
CATS = [("cheezit", "Cheezit", unreal.CatId.CHEEZIT), ("oreo", "Oreo", unreal.CatId.OREO), ("tokoyami", "Tokoyami", unreal.CatId.TOKOYAMI)]


def read_glb_materials(path):
    """glTF material definitions (name -> dict) straight from the GLB JSON chunk (read-only).

    Interchange turns glTF materials into plain Materials whose textures feed material-function
    calls; they expose no parameters, so the textures/factors are taken from the source instead."""
    import struct
    with open(path, "rb") as f:
        head = f.read(20)
        n = struct.unpack_from("<I", head, 12)[0]
        j = json.loads(f.read(n))
    images = [im.get("name") for im in j.get("images", [])]
    tex_img = [images[t["source"]] if "source" in t else None for t in j.get("textures", [])]
    out = {}
    for m in j.get("materials", []):
        pbr = m.get("pbrMetallicRoughness", {})
        ext = m.get("extensions", {})
        d = {
            "base_tex": tex_img[pbr["baseColorTexture"]["index"]] if "baseColorTexture" in pbr else None,
            "base_factor": pbr.get("baseColorFactor", [1, 1, 1, 1]),
            "rough_tex": tex_img[pbr["metallicRoughnessTexture"]["index"]] if "metallicRoughnessTexture" in pbr else None,
            "roughness": pbr.get("roughnessFactor", 1.0),
            "normal_tex": tex_img[m["normalTexture"]["index"]] if "normalTexture" in m else None,
            "normal_scale": m.get("normalTexture", {}).get("scale", 1.0),
            "specular": ext.get("KHR_materials_specular", {}).get("specularFactor", 1.0),
            "clearcoat": ext.get("KHR_materials_clearcoat", {}).get("clearcoatFactor"),
            "clearcoat_roughness": ext.get("KHR_materials_clearcoat", {}).get("clearcoatRoughnessFactor"),
        }
        out[m.get("name")] = d
    return out


def apply_gltf_material(mi, g, dest, cat):
    """Wire the glTF textures/factors onto a cat master instance (BaseColorTex*Tint, NormalTex, RoughnessTex.G*Roughness)."""
    MEL = unreal.MaterialEditingLibrary
    if not g:
        warn("%s: no glTF material for %s" % (cat, mi.get_name()))
        return

    def tex(img_name, srgb, normal=False):
        if not img_name:
            return None
        t = mi_by_path("%s/Textures/%s" % (dest, img_name))
        if t is None:
            warn("%s: texture %s not imported" % (cat, img_name))
            return None
        changed = False
        if bool(t.get_editor_property("srgb")) != srgb:
            t.set_editor_property("srgb", srgb)
            changed = True
        want = unreal.TextureCompressionSettings.TC_NORMALMAP if normal else (
            unreal.TextureCompressionSettings.TC_DEFAULT if srgb else unreal.TextureCompressionSettings.TC_MASKS)
        if t.get_editor_property("compression_settings") != want:
            t.set_editor_property("compression_settings", want)
            changed = True
        if changed:
            EAL.save_loaded_asset(t)
        return t

    base = tex(g["base_tex"], True)
    if base is not None:
        MEL.set_material_instance_texture_parameter_value(mi, "BaseColorTex", base)
    f = g["base_factor"]
    MEL.set_material_instance_vector_parameter_value(mi, "BaseColorTint", unreal.LinearColor(f[0], f[1], f[2], f[3]))
    nrm = tex(g["normal_tex"], False, normal=True)
    if nrm is not None:
        MEL.set_material_instance_texture_parameter_value(mi, "NormalTex", nrm)
        # Blender Normal Map strength (glTF normalTexture.scale); Interchange's own materials honour it, ours must too
        MEL.set_material_instance_scalar_parameter_value(mi, "NormalScale", float(g["normal_scale"]))
    rough = tex(g["rough_tex"], False)
    if rough is not None:
        MEL.set_material_instance_texture_parameter_value(mi, "RoughnessTex", rough)
        MEL.set_material_instance_static_switch_parameter_value(mi, "UseRoughnessTex", True)
    MEL.set_material_instance_scalar_parameter_value(mi, "Roughness", max(0.0, min(1.0, g["roughness"])))
    # glTF F0 = 0.04 * specularFactor; UE F0 = 0.08 * Specular
    MEL.set_material_instance_scalar_parameter_value(mi, "Specular", 0.5 * g["specular"])
    if g["clearcoat"] is not None:
        MEL.set_material_instance_scalar_parameter_value(mi, "ClearCoat", g["clearcoat"])
        MEL.set_material_instance_scalar_parameter_value(mi, "ClearCoatRoughness", g["clearcoat_roughness"] or 0.0)
    log("cat material", mi.get_name(), "base", g["base_tex"], "normal", g["normal_tex"], "rough", g["rough_tex"],
        "tint", [round(x, 3) for x in f[:3]], "spec %.2f" % (0.5 * g["specular"]))


def build_cats(M):
    # Import all three first (Cheezit defines the shared 31-bone USkeleton), then post-process:
    # editing a mesh while the next import references its skeleton aborts that import.
    skeleton = None
    for src_name, name, cid in CATS:
        dest = "/Game/Characters/Cats/%s" % name
        ensure_import(os.path.join(CATS_SRC, src_name + ".glb"), dest, "cat", skeleton)
        skms = assets_in(dest, unreal.SkeletalMesh)
        if skms and skeleton is None:
            # persist Cheezit first: Interchange silently aborts an import that references an in-flight skeleton
            save_all()
            skeleton = unreal.load_asset(skms[0].get_editor_property("skeleton").get_path_name())
    for src_name, name, cid in CATS:
        dest = "/Game/Characters/Cats/%s" % name
        skms = assets_in(dest, unreal.SkeletalMesh)
        if not skms:
            warn("no skeletal mesh imported for %s" % name)
            continue
        skm = skms[0]
        shared = skm.get_editor_property("skeleton")
        REPORT["alignment"]["skeleton_" + name] = shared.get_path_name() if shared else None
        anims = assets_in(dest, unreal.AnimSequence)
        gltf_mats = read_glb_materials(os.path.join(CATS_SRC, src_name + ".glb"))
        # --- materials: Cloth coat (Cheezit/Oreo) / Specular 0.12 coat (Tokoyami), ClearCoat eye
        mats = list(skm.get_editor_property("materials"))
        for i, sm in enumerate(mats):
            src = sm.get_editor_property("material_interface")
            slot = str(sm.get_editor_property("material_slot_name"))
            low = slot.lower()
            parent = None
            if "coat" in low:
                parent = M["coatspec"] if name == "Tokoyami" else M["cloth"]
            elif "eye" in low:
                parent = M["eye"]
            elif "whisker" in low:
                parent = M["opaque"]
            if parent is None or src is None:
                continue
            mi = LIB.make_instance_from(src, parent, "%s/MI_%s" % (dest, slot))
            apply_gltf_material(mi, gltf_mats.get(slot) or gltf_mats.get(src.get_name()), dest, name)
            unreal.MaterialEditingLibrary.update_material_instance(mi)
            sm.set_editor_property("material_interface", mi)
            mats[i] = sm
        skm.set_editor_property("materials", mats)
        # --- verification: paws on Z=0, ear height, forward axis from the reference pose
        mn, mx = LIB.get_skeletal_mesh_bounds(skm)
        head = LIB.get_ref_pose_bone_location(skm, "Head")
        pelvis = LIB.get_ref_pose_bone_location(skm, "Pelvis")
        fwd = unreal.Vector(head.x - pelvis.x, head.y - pelvis.y, 0.0)
        yaw = math.degrees(math.atan2(fwd.y, fwd.x)) if (abs(fwd.x) + abs(fwd.y)) > 1e-3 else 0.0
        REPORT["alignment"]["cat_" + name] = {
            "bounds_min": [mn.x, mn.y, mn.z], "bounds_max": [mx.x, mx.y, mx.z],
            "height_cm": mx.z - mn.z, "paw_contact_z": mn.z, "ref_forward_yaw_deg": yaw,
            "mesh_yaw_offset_needed": -yaw, "clips_imported": len(anims),
        }
        if abs(mn.z) > 0.5:
            warn("%s paws not at Z=0 (min z %.2f)" % (name, mn.z))
        if not (28.0 <= mx.z - mn.z <= 42.0):
            warn("%s unexpected height %.1f cm" % (name, mx.z - mn.z))
        prof = LIB.build_cat_profile(cid, "%s/DA_%s" % (dest, name), skm, anims, dest)
        n_clips = len(prof.get_editor_property("clips"))
        REPORT["counts"]["clips_" + name] = n_clips
        if n_clips < 27:
            warn("%s: only %d/27 clips matched" % (name, n_clips))
        log("cat", name, "mesh", skm.get_name(), "anims", len(anims), "clips", n_clips, "forward yaw %.1f" % yaw, "height %.1f" % (mx.z - mn.z))
    save_all()


# ------------------------------------------------------------------------------------------------
# Step: world imports + materials
# ------------------------------------------------------------------------------------------------
HERO_FOLDERS = {
    "shell": "/Game/World/HeroShell/shell", "yard": "/Game/World/HeroShell/yard",
    "downstairs": "/Game/World/Furniture/downstairs", "garage": "/Game/World/Furniture/garage",
    "upstairs_hall": "/Game/World/Furniture/upstairs_hall", "master": "/Game/World/Furniture/master",
    "kid1": "/Game/World/Furniture/kid1", "kid2": "/Game/World/Furniture/kid2", "glass": "/Game/World/HeroGlass",
}
PROP_ZONES = ["downstairs", "kid1", "kid2", "master", "upstairs_hall", "yard", "garage"]


def _matkey(name):
    return re.sub(r"[^a-z0-9]+", "_", name.lower()).strip("_")


_TRANSLUCENT = None
_SHEEN = None
_GLB_CACHE = {}


def sheen_params(name):
    global _SHEEN
    if _SHEEN is None:
        try:
            _SHEEN = {_matkey(k): v for k, v in load_manifest("_translucent_materials.json").get("sheen", {}).items()}
        except (OSError, ValueError):
            _SHEEN = {}
    return _SHEEN.get(_matkey(name))


def gltf_material_for(sm, slot):
    """(glTF material dict, import folder) for a mesh slot, from the GLB the mesh's folder was imported from."""
    path = sm.get_path_name()
    for dest, src in sorted(IMPORT_SOURCES.items(), key=lambda kv: -len(kv[0])):
        if path.startswith(dest + "/") and src.lower().endswith(".glb"):
            if src not in _GLB_CACHE:
                _GLB_CACHE[src] = {_matkey(k): v for k, v in read_glb_materials(src).items() if k}
            return _GLB_CACHE[src].get(_matkey(slot)), dest
    return None, None


def fabric_instance_for(sm, slot, src_mat, M, sp):
    """FabricSheen instance: glTF base/normal/roughness + Cycles sheen profile fitted to the furnace test
    (roughness 0.5: K 0.69, P 2.16; roughness 0.3: K 0.73, P 5.06; linear in between)."""
    g, dest = gltf_material_for(sm, slot)
    if g is None:
        return None
    path = "/Game/Materials/Fabric/MI_" + re.sub(r"[^A-Za-z0-9_]", "_", slot)[:60]
    mi = LIB.make_instance_from(src_mat, M["fabric"], path)
    apply_gltf_material(mi, g, dest, "fabric")
    r = max(0.1, min(1.0, float(sp.get("roughness", 0.5))))
    MEL = unreal.MaterialEditingLibrary
    MEL.set_material_instance_scalar_parameter_value(mi, "SheenWeight", float(sp["weight"]))
    t = sp.get("tint", [1, 1, 1])
    MEL.set_material_instance_vector_parameter_value(mi, "SheenColor", unreal.LinearColor(t[0], t[1], t[2], 1.0))
    MEL.set_material_instance_scalar_parameter_value(mi, "SheenK", max(0.3, min(1.0, 0.69 + (0.5 - r) * 0.2)))
    MEL.set_material_instance_scalar_parameter_value(mi, "SheenP", max(1.2, min(8.0, 2.16 + (0.5 - r) * 14.5)))
    MEL.update_material_instance(mi)
    REPORT["counts"]["fabric_sheen_instances"] = REPORT["counts"].get("fabric_sheen_instances", 0) + 1
    return mi


def translucent_optics(name):
    """Blender optics (transmission, alpha, roughness, base) recorded by the exporter for this material, or None."""
    global _TRANSLUCENT
    if _TRANSLUCENT is None:
        try:
            _TRANSLUCENT = {_matkey(k): v for k, v in load_manifest("_translucent_materials.json")["translucent"].items()}
        except (OSError, KeyError, ValueError):
            warn("no _translucent_materials.json manifest; glass routing falls back to names only")
            _TRANSLUCENT = {}
    return _TRANSLUCENT.get(_matkey(name))


_LIGHT_PATH = None
_LIGHT_PATH_MI = {}


def light_path_transparency(name):
    """Cycles light-path transparency of this material ({rays, color}; exporter step 'lightpath') or None."""
    global _LIGHT_PATH
    if _LIGHT_PATH is None:
        try:
            _LIGHT_PATH = {_matkey(k): v for k, v in load_manifest("_translucent_materials.json").get("light_path_transparent", {}).items()}
        except (OSError, KeyError, ValueError):
            _LIGHT_PATH = {}
        if not _LIGHT_PATH:
            warn("no light_path_transparent entries in _translucent_materials.json (run the exporter's lightpath step)")
    return _LIGHT_PATH.get(_matkey(name))


def with_light_path(g, name, M):
    """The glass instance for a Blender material that uses Cycles' light-path trick (shadow / diffuse rays see a
    Transparent BSDF): a child of the routed glass instance with the master's LightPath* parameters set, so the
    path tracer passes sunlight and bounce light through those panes like Cycles does."""
    lp = light_path_transparency(name)
    if lp is None or g is None or g == M.get("water"):
        return g
    sh, df = "Is Shadow Ray" in lp["rays"], "Is Diffuse Ray" in lp["rays"]
    if not (sh or df):
        return g
    c = [max(0.0, min(1.0, x)) for x in lp["color"][:3]]
    key = (g.get_path_name(), sh, df, tuple(round(x, 3) for x in c))
    if key not in _LIGHT_PATH_MI:
        path = "/Game/Materials/Glass/%s_LP%s%s_%03d%03d%03d" % (g.get_name(), "S" if sh else "", "D" if df else "", *[int(round(x * 1000)) % 1000 for x in c])
        mi = LIB.make_instance_from(None, g, path)
        MEL = unreal.MaterialEditingLibrary
        MEL.set_material_instance_scalar_parameter_value(mi, "LightPathShadowTransparent", 1.0 if sh else 0.0)
        MEL.set_material_instance_scalar_parameter_value(mi, "LightPathDiffuseTransparent", 1.0 if df else 0.0)
        MEL.set_material_instance_vector_parameter_value(mi, "LightPathTransparentColor", unreal.LinearColor(c[0], c[1], c[2], 1.0))
        MEL.update_material_instance(mi)
        REPORT["counts"]["light_path_glass_instances"] = REPORT["counts"].get("light_path_glass_instances", 0) + 1
        log("  light-path glass:", name, "->", path, lp["rays"], c)
        _LIGHT_PATH_MI[key] = mi
        if g == M.get("frosted_window") and M.get("frosted_pt") is not None:
            # path-tracer twin (UCatGraphicsSubsystem swaps "<MI>_PT" in for Mode 1): a pane lit by the real
            # outdoor light through Lambertian transmission instead of the Lumen-side DaylightGlow constant
            tw = LIB.make_instance_from(None, M["frosted_pt"], path + "_PT")
            MEL.update_material_instance(tw)
            log("  frosted pane path-tracer twin:", path + "_PT")
    return _LIGHT_PATH_MI[key]


_OPAQUE = None


def is_known_opaque(name):
    """True when the exporter saw a plain opaque Principled surface (name rules must not turn it into glass)."""
    global _OPAQUE
    if _OPAQUE is None:
        try:
            _OPAQUE = {_matkey(k) for k in load_manifest("_translucent_materials.json").get("opaque", [])}
        except (OSError, KeyError, ValueError):
            _OPAQUE = set()
    return _matkey(name) in _OPAQUE


def is_light_lens(name):
    """Coloured vehicle light lenses keep their Interchange material. Whole-token match: 'tempered' is not 'red'."""
    tok = set(_matkey(name).split("_"))
    return bool(tok & {"red", "orange", "amber", "indicator", "indicators", "tail", "taillight", "lens", "turnsignal"}) \
        or any(k in _matkey(name) for k in ("headlight", "backlight", "back_light", "turn_signal"))


def glass_material_for(name, M):
    low = name.lower()
    if low in ("pool_water",) or ("pool" in low and "water" in low and "line" not in low):
        return M["water"]
    if is_known_opaque(name):
        return None
    if "glass_frosted" in low and M.get("frosted_window") is not None:
        return M["frosted_window"]
    if "frosted" in low:
        return M["frosted"]
    if "smoked" in low:
        return M["glass_dark"]
    opt = translucent_optics(name)
    if opt is not None and not is_light_lens(name):
        # route by optics: glTF transmission/BLEND left as Interchange translucency is lit by Lumen's translucency
        # volume and reads as self-lit (bulb covers, soap bottles, acrylic, shelves, mesh screens)
        b = opt["base"]
        lum = 0.2126 * b[0] + 0.7152 * b[1] + 0.0722 * b[2]
        if opt["transmission"] > 0.3:
            parent = M["frosted"] if opt["roughness"] >= 0.25 else (M["glass_dark"] if lum < 0.05 else M["glass"])
            if max(b) - min(b) > 0.15 and lum >= 0.05:
                # coloured glass (cobalt bottles, tinted acrylic): its own instance transmitting the Blender colour
                mi = LIB.make_instance_from(None, parent, "/Game/Materials/Glass/MI_" + re.sub(r"[^A-Za-z0-9_]", "_", name)[:60])
                MEL = unreal.MaterialEditingLibrary
                MEL.set_material_instance_vector_parameter_value(mi, "TransmittanceColor", unreal.LinearColor(b[0], b[1], b[2], 1.0))
                MEL.update_material_instance(mi)
                return mi
            return parent
        return M["frosted"] if opt["alpha"] < 0.6 or opt["roughness"] >= 0.25 else M["glass_dark"]
    if "glass" in low or "window" in low or "windshield" in low:
        return None if is_light_lens(name) else M["glass"]
    return None


_VEH_GLASS = {}


def vehicle_glass_for(name, M):
    """Vehicle windows: Cycles tints transmission by the base colour per surface, and the templates range from
    near-clear (0.8-1.0) to privacy glass (0.1). One instance per Blender material carries that tint; the fixed
    MI_Glass_Vehicle (0.32) remains for windows without recorded optics."""
    if name in _VEH_GLASS:
        return _VEH_GLASS[name]
    opt = translucent_optics(name)
    if opt is None:
        return M["glass_vehicle"]
    t = [max(0.02, min(1.0, c)) for c in opt["base"][:3]]
    mi = LIB.make_instance_from(None, M["glass"], "/Game/Materials/Glass/MI_Veh_" + re.sub(r"[^A-Za-z0-9_]", "_", name)[:60])
    MEL = unreal.MaterialEditingLibrary
    MEL.set_material_instance_vector_parameter_value(mi, "TransmittanceColor", unreal.LinearColor(t[0], t[1], t[2], 1.0))
    MEL.update_material_instance(mi)
    REPORT["counts"]["vehicle_glass_instances"] = REPORT["counts"].get("vehicle_glass_instances", 0) + 1
    _VEH_GLASS[name] = mi
    return mi


def apply_phys(mat_iface, M):
    if mat_iface is None:
        return
    low = mat_iface.get_name().lower()
    for pm_name, keys in PHYS_KEYWORDS:
        if any(k in low for k in keys):
            pm = M["phys"].get(pm_name)
            if pm is not None and isinstance(mat_iface, (unreal.MaterialInstanceConstant, unreal.Material)):
                try:
                    mat_iface.set_editor_property("phys_material", pm)
                except Exception:  # noqa: BLE001
                    pass
            return


def is_body_paint(name):
    """Same rule as the exporter: strip the template '_paint_<hex>' suffix, then require 'car paint'."""
    base = re.sub(r"_paint_[0-9A-Fa-f]{6}$", "", name)
    return re.search(r"car\s*paint", base, re.I) is not None


def original_slot_material(sm, slot, current):
    """The Interchange-imported material for a slot (<mesh root>/Materials/<slot>), so a rebuild without reimport
    derives instances from the glTF source rather than from the instance it already assigned."""
    parts = sm.get_path_name().split(".")[0].split("/")
    for depth in range(len(parts) - 1, 2, -1):
        cand = "/".join(parts[:depth]) + "/Materials/" + slot
        if unreal.EditorAssetLibrary.does_asset_exist(cand):
            m = unreal.EditorAssetLibrary.load_asset(cand)
            if m is not None:
                return m
    return current


LUMEN_CARDS = 32  # engine maximum (MeshCardRepresentation MaxCardsPerMesh); the default 12 left surface-cache holes


def set_lumen_cards(sm, cards=LUMEN_CARDS):
    """Raise the mesh's Lumen card budget (rebuilds the mesh only when the value changes). C++ helper: the
    StaticMeshEditorSubsystem is not available in commandlets."""
    try:
        return 1 if LIB.set_max_lumen_mesh_cards(sm, cards) else 0
    except Exception as e:  # noqa: BLE001
        warn("lumen cards %s: %s" % (sm.get_name(), e))
    return 0


def remap_mesh_materials(sm, M, vehicle_paint_names=None):
    changed = 0
    water = []
    for i, st in enumerate(sm.get_editor_property("static_materials")):
        mi = st.get_editor_property("material_interface")
        slot = str(st.get_editor_property("material_slot_name"))
        names = [slot] + ([mi.get_name()] if mi else [])
        new = None
        for n in names:
            if vehicle_paint_names and any(p.lower() in n.lower() for p in vehicle_paint_names):
                new = M["paint"]
                break
            if "curtain_bath1" in n.lower() or "showercurtain" in n.lower():
                src = original_slot_material(sm, slot, mi)
                new = LIB.make_instance_from(src, M["foliage"], "/Game/Materials/MI_Bath1_ShowerCurtain_Full")
                # Cycles light path: shadow + diffuse rays see a Transparent BSDF (0.74) - the master cuts those
                # path-tracer rays out stochastically with this probability (both ray types share one fraction)
                lp = light_path_transparency(strip_prefix(n)) or light_path_transparency(slot)
                if lp and {"Is Shadow Ray", "Is Diffuse Ray"} & set(lp["rays"]):
                    t = sum(max(0.0, min(1.0, x)) for x in lp["color"][:3]) / 3.0
                    unreal.MaterialEditingLibrary.set_material_instance_scalar_parameter_value(new, "LightPathTransparent", t)
                    log("  shower curtain light path:", lp["rays"], "transparent %.3f" % t)
                if lp and "translucent_weight" in lp:
                    # camera-ray Mix(Principled, Translucent): reflection / transmission split of the print
                    unreal.MaterialEditingLibrary.set_material_instance_scalar_parameter_value(new, "TranslucentWeight", lp["translucent_weight"])
                    log("  shower curtain translucent weight %.3f" % lp["translucent_weight"])
                else:
                    warn("shower curtain: no translucent_weight in the light-path manifest (rerun the exporter lightpath step)")
                unreal.MaterialEditingLibrary.update_material_instance(new)
                tex = unreal.MaterialEditingLibrary.get_material_instance_texture_parameter_value(new, "BaseColorTex")
                log("  shower curtain:", sm.get_name(), "slot", slot, "from", src.get_path_name() if src else None, "tex", tex.get_name() if tex else None)
                if tex is None:
                    warn("shower curtain lost its print texture (%s)" % sm.get_name())
                break
            g = glass_material_for(strip_prefix(n), M)
            if g is not None:
                if vehicle_paint_names is not None and g == M["glass"]:
                    g = vehicle_glass_for(strip_prefix(n), M)
                new = with_light_path(g, strip_prefix(n), M)
                break
            sp = sheen_params(strip_prefix(n))
            if sp is not None and n == slot:
                # Interchange maps glTF sheen to UE Cloth, ~10x Cycles' face-on sheen (washed-out fabrics)
                new = fabric_instance_for(sm, slot, original_slot_material(sm, slot, mi), M, sp)
                if new is not None:
                    break
        if new is not None and new != mi:
            sm.set_material(i, new)
            changed += 1
        else:
            apply_phys(mi, M)
        if new is not None and new == M["water"]:
            water.append(i)
    if water:
        # Cycles' Pool_Water passes shadow rays (Light Path mix to Transparent): the surface must not shadow the pool
        n = LIB.set_material_sections_cast_shadow(sm, water, False)
        log("  water sections without shadow:", sm.get_name(), water, "changed", n)
    return changed


def check_bounds(sm, mn, mx, tag):
    b = sm.get_bounding_box()
    # manifest bounds are (100x, -100y, 100z) of Blender min/max, so Y may be swapped
    mn, mx = [min(a, c) for a, c in zip(mn, mx)], [max(a, c) for a, c in zip(mn, mx)]
    err = max(abs(b.min.x - mn[0]), abs(b.min.y - mn[1]), abs(b.min.z - mn[2]),
              abs(b.max.x - mx[0]), abs(b.max.y - mx[1]), abs(b.max.z - mx[2]))
    REPORT["alignment"].setdefault(tag, []).append(round(err, 3))
    return err


def build_world(M):
    layout = load_manifest("_hero_layout.json")
    inst = load_manifest("_instances.json")
    # ---- hero zones
    for zone, folder in HERO_FOLDERS.items():
        ensure_import(os.path.join(RAW, "Hero", "hero_%s.glb" % zone), folder, "static")
    hero = {}
    for folder in HERO_FOLDERS.values():
        hero.update(mesh_map(folder))
    worst = 0.0
    for e in layout["hero_static"]:
        sm = hero.get(e["mesh"])
        if sm is None:
            warn("hero mesh %s not imported" % e["mesh"])
            continue
        worst = max(worst, check_bounds(sm, e["bbox_min_ue"], e["bbox_max_ue"], "hero_bbox_err"))
        remap_mesh_materials(sm, M)
        REPORT["counts"]["lumen_cards_raised"] = REPORT["counts"].get("lumen_cards_raised", 0) + set_lumen_cards(sm)
    REPORT["alignment"]["hero_worst_err_uu"] = worst
    log("hero alignment worst error %.3f UU" % worst)
    if worst >= 0.5:
        warn("hero alignment error %.3f UU exceeds 0.5 UU" % worst)
    # ---- doors / props
    ensure_import(os.path.join(RAW, "Doors", "doors_hero.glb"), "/Game/World/Doors", "static")
    for zone in PROP_ZONES:
        ensure_import(os.path.join(RAW, "Props", "props_%s.glb" % zone), "/Game/World/Props/%s" % zone, "static")
    for sm in mesh_map("/Game/World/Doors").values():
        remap_mesh_materials(sm, M)
        set_lumen_cards(sm)
    props = load_manifest("props_manifest.json")["props"]
    pm = {}
    for zone in PROP_ZONES:
        pm.update(mesh_map("/Game/World/Props/%s" % zone))
    perr = 0.0
    for p in props:
        sm = pm.get(p["mesh"])
        if sm is None:
            warn("prop mesh %s missing" % p["mesh"])
            continue
        b = sm.get_bounding_box()
        c = [(b.min.x + b.max.x) * 0.5, (b.min.y + b.max.y) * 0.5, (b.min.z + b.max.z) * 0.5]
        perr = max(perr, max(abs(x) for x in c))
        remap_mesh_materials(sm, M)
        set_lumen_cards(sm)
    REPORT["alignment"]["props_worst_center_err_uu"] = perr
    # ---- neighbourhood + vehicles + grass + sky
    for i in range(nb_chunk_files()):
        ensure_import(os.path.join(RAW, "Instances", "nb_chunks_%02d.glb" % i), "/Game/World/NeighborhoodInstances/Chunks/%02d" % i, "static")
    ensure_import(os.path.join(RAW, "Instances", "nb_instanced.glb"), "/Game/World/NeighborhoodInstances/ISM", "static")
    ensure_import(os.path.join(RAW, "Instances", "vehicles.glb"), "/Game/World/NeighborhoodInstances/Vehicles", "static")
    ensure_import(os.path.join(RAW, "Instances", "grass_tuft.glb"), "/Game/World/Grass/Import", "static")
    ensure_import(os.path.join(RAW, "Sky", "environment_sky.exr"), "/Game/World/Sky/Lighting", "sky")
    ensure_import(os.path.join(RAW, "Sky", "environment_sky_visible.exr"), "/Game/World/Sky/Visible", "sky")
    chunks = {}
    for i in range(nb_chunk_files()):
        chunks.update(mesh_map("/Game/World/NeighborhoodInstances/Chunks/%02d" % i))
    cerr = 0.0
    for c in inst["nb_chunks"]:
        sm = chunks.get(c["mesh"])
        if sm is None:
            warn("chunk %s missing" % c["mesh"])
            continue
        cerr = max(cerr, check_bounds(sm, c["bbox_min_ue"], c["bbox_max_ue"], "chunk_bbox_err"))
        remap_mesh_materials(sm, M)
    REPORT["alignment"]["chunks_worst_err_uu"] = cerr
    for sm in mesh_map("/Game/World/NeighborhoodInstances/ISM").values():
        remap_mesh_materials(sm, M)
    veh = mesh_map("/Game/World/NeighborhoodInstances/Vehicles")
    for v in inst["veh"]:
        sm = veh.get(v["mesh"])
        if sm is not None:
            remap_mesh_materials(sm, M, [n for n in (v.get("paint_material_names") or []) if is_body_paint(n)])
    tuft = [m for k, m in mesh_map("/Game/World/Grass/Import").items() if k in ("GrassTuft", "grass_tuft")]
    if tuft:
        b = tuft[0].get_bounding_box()
        mi = LIB.make_instance_from(None, M["grass"], "/Game/World/Grass/M_GrassTuft")
        unreal.MaterialEditingLibrary.set_material_instance_scalar_parameter_value(mi, "TuftHeight", max(1.0, b.max.z - b.min.z))
        unreal.MaterialEditingLibrary.update_material_instance(mi)
        tuft[0].set_material(0, mi)
        if not EAL.does_asset_exist("/Game/World/Grass/SM_GrassTuft"):
            EAL.duplicate_loaded_asset(tuft[0], "/Game/World/Grass/SM_GrassTuft")
    # sky dome material instance
    vis = assets_in("/Game/World/Sky/Visible", unreal.TextureCube)
    lit = assets_in("/Game/World/Sky/Lighting", unreal.TextureCube)
    if not lit:
        warn("environment_sky.exr did not import as a TextureCube: %s" % [a.get_class().get_name() for a in assets_in("/Game/World/Sky/Lighting")])
    k = SUN_LUX / load_manifest("lighting_manifest.json")["sun"]["strength_w_m2"]
    sky_mi = LIB.make_instance_from(None, M["sky"], "/Game/Materials/MI_SkyDome")
    if vis:
        unreal.MaterialEditingLibrary.set_material_instance_texture_parameter_value(sky_mi, "SkyCube", vis[0])
    unreal.MaterialEditingLibrary.set_material_instance_scalar_parameter_value(sky_mi, "SkyScale", k)
    unreal.MaterialEditingLibrary.update_material_instance(sky_mi)
    save_all()


# ------------------------------------------------------------------------------------------------
# Step: collision
# ------------------------------------------------------------------------------------------------
# Material-slot keywords of thin decorative parts (trailing pothos vines, leaves) that must not become prop hulls:
# a hull around vines hanging over a shelf edge wraps the shelf board and wedges the prop in place.
FOLIAGE_KEYWORDS = ["Stem", "Leaf", "Leaves", "Vine", "Foliage", "Frond", "Petal"]


def build_collision():
    n_cas = n_cvx = 0
    for folder in list(HERO_FOLDERS.values()) + ["/Game/World/Doors", "/Game/World/NeighborhoodInstances"]:
        for sm in assets_in(folder, unreal.StaticMesh):
            info = LIB.set_complex_as_simple(sm, True)
            if n_cas < 3 or "has_tri=0" in info:
                log("complex collision", sm.get_name(), info)
            if "has_tri=0" in info:
                warn("no triangle collision for %s (%s)" % (sm.get_name(), info))
            n_cas += 1
    props = {p["mesh"]: p for p in load_manifest("props_manifest.json")["props"]}
    for zone in PROP_ZONES:
        for name, sm in mesh_map("/Game/World/Props/%s" % zone).items():
            p = props.get(name)
            small = p is not None and max(p["size_cm"]) < 6.0
            info = LIB.set_simple_collision(sm, not small, 4, FOLIAGE_KEYWORDS)
            if n_cvx < 3 or "excluded_sections=0" not in info:
                log("prop collision", name, info)
            n_cvx += 1
    for sm in assets_in("/Game/World/Grass", unreal.StaticMesh):
        LIB.set_simple_collision(sm, False, 1, [])
        bs = sm.get_editor_property("body_setup")
        if bs:
            set_enum(bs, "collision_trace_flag", "DEFAULT")
    REPORT["counts"]["complex_as_simple_meshes"] = n_cas
    REPORT["counts"]["convex_prop_meshes"] = n_cvx
    log("collision: %d ComplexAsSimple, %d prop convex/box" % (n_cas, n_cvx))
    save_all()


# ------------------------------------------------------------------------------------------------
# Step: level
# ------------------------------------------------------------------------------------------------
EAS = None


def spawn(cls, loc=(0, 0, 0), rot=(0, 0, 0), label=None, folder=None):
    a = EAS.spawn_actor_from_class(cls, v3(loc), unreal.Rotator(roll=rot[0], pitch=rot[1], yaw=rot[2]))
    if a is not None:
        if label:
            a.set_actor_label(label)
        if folder:
            a.set_folder_path(folder)
    return a


def nb_chunk_files():
    """Number of Instances/nb_chunks_NN.glb files (8 meshes each; the glass split doubled the neighbourhood chunks)."""
    n = 0
    while os.path.exists(os.path.join(RAW, "Instances", "nb_chunks_%02d.glb" % n)):
        n += 1
    return n


def static_actor(sm, label, folder, loc=(0, 0, 0), rot=(0, 0, 0), scale=None, mobility="STATIC"):
    a = spawn(unreal.StaticMeshActor, loc, rot, label, folder)
    c = a.static_mesh_component
    set_enum(c, "mobility", mobility)
    c.set_static_mesh(sm)
    if scale is not None:
        a.set_actor_scale3d(v3(scale))
    return a, c


def ev100_for(ev):
    k = SUN_LUX / load_manifest("lighting_manifest.json")["sun"]["strength_w_m2"]
    return math.log2(k / 1.2) - ev


def build_level(M):
    global EAS
    EAS = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    les = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    if EAL.does_asset_exist(MAP):
        EAL.delete_asset(MAP)
    # A force-delete can leave the generated .umap on disk (e.g. after an interrupted run); the map is
    # build output under UnrealCatSim/Content, so remove the stale file and rescan before recreating it.
    umap = os.path.join(PROJ, "Content", *MAP.split("/")[2:]) + ".umap"
    if os.path.isfile(umap):
        os.remove(umap)
        unreal.AssetRegistryHelpers.get_asset_registry().scan_paths_synchronous([MAP.rsplit("/", 1)[0]], True)
    # a force-deleted world package can linger in memory until GC and makes new_level reject the path
    unreal.SystemLibrary.collect_garbage()
    if not les.new_level(MAP):
        raise RuntimeError("could not create %s" % MAP)
    lighting = load_manifest("lighting_manifest.json")
    layout = load_manifest("_hero_layout.json")
    inst = load_manifest("_instances.json")
    k = SUN_LUX / lighting["sun"]["strength_w_m2"]

    # ---- hero static architecture / furniture / glass
    hero = {}
    for folder in HERO_FOLDERS.values():
        hero.update(mesh_map(folder))
    for e in layout["hero_static"]:
        sm = hero.get(e["mesh"])
        if sm is None:
            continue
        a, c = static_actor(sm, e["mesh"], "Hero/%s" % ("Glass" if e.get("glass") else e["zone"]))
        if e.get("glass"):
            # transmissive: no opaque raster/RT shadow (light reaches the rooms); path tracer handles refraction
            c.set_editor_property("cast_shadow", False)
    REPORT["counts"]["hero_actors"] = len(layout["hero_static"])

    # ---- neighbourhood chunks (world space) + ISM groups
    chunks = {}
    for i in range(nb_chunk_files()):
        chunks.update(mesh_map("/Game/World/NeighborhoodInstances/Chunks/%02d" % i))
    for cdef in inst["nb_chunks"]:
        sm = chunks.get(cdef["mesh"])
        if sm is not None:
            a, c = static_actor(sm, cdef["mesh"], "Neighborhood/Chunks")
            if cdef["mesh"].endswith("_gl"):
                # the chunk's glass, split off by the exporter (ue_translucent): no opaque shadow, like the hero glass
                c.set_editor_property("cast_shadow", False)
    ism_meshes = mesh_map("/Game/World/NeighborhoodInstances/ISM")
    grp = spawn(unreal.CatInstancedGroup, label="NeighborhoodISM", folder="Neighborhood")
    n_inst = 0
    for d in inst["ism"]:
        sm = ism_meshes.get(d["mesh"])
        if sm is None:
            warn("ISM mesh %s missing" % d["mesh"])
            continue
        xfs = [unreal.Transform(v3(i["loc"]), unreal.Quat(*i["quat"]).rotator(), v3(i["scale"])) for i in d["instances"]]
        grp.add_instanced_mesh(sm, xfs, [], 0, True, 0.0)
        n_inst += len(xfs)
    veh_meshes = mesh_map("/Game/World/NeighborhoodInstances/Vehicles")
    vgrp = spawn(unreal.CatInstancedGroup, label="VehiclesAndTemplates", folder="Neighborhood")
    for d in inst["veh"]:
        sm = veh_meshes.get(d["mesh"])
        if sm is None:
            warn("vehicle mesh %s missing" % d["mesh"])
            continue
        xfs, custom = [], []
        for i in d["instances"]:
            xfs.append(unreal.Transform(v3(i["loc"]), unreal.Quat(*i["quat"]).rotator(), v3(i["scale"])))
            col = i.get("color_srgb") or [0.5, 0.5, 0.5]
            custom += [srgb_to_linear(c) for c in col[:3]]
        is_vehicle = d.get("kind") == "vehicle"
        vgrp.add_instanced_mesh(sm, xfs, custom if is_vehicle else [], 3 if is_vehicle else 0, True, 0.0)
        n_inst += len(xfs)
    REPORT["counts"]["ism_instances"] = n_inst

    # ---- doors
    door_meshes = mesh_map("/Game/World/Doors")
    n_doors = 0
    for d in load_manifest("doors_manifest.json")["doors"]:
        sm = door_meshes.get(d["mesh"])
        if sm is None:
            warn("door mesh %s missing" % d["mesh"])
            continue
        yaw = float(d.get("closed_yaw_ue", 0.0))
        a = spawn(unreal.InteractableDoor, d["pivot_ue"], (0, 0, yaw), d["id"], "Doors")
        leaf = a.get_editor_property("leaf")
        leaf.set_static_mesh(sm)
        if d.get("glass_mesh"):
            # the leaf's glass as its own all-translucent mesh (exporter build_split): Lumen's ray masks are per mesh
            gsm = door_meshes.get(d["glass_mesh"])
            if gsm is None:
                warn("door glass mesh %s missing" % d["glass_mesh"])
            else:
                a.get_editor_property("leaf_glass").set_static_mesh(gsm)
        setp(a, "door_id", d["id"])
        setp(a, "label", unreal.Text(d.get("label", d["id"])))
        t = d["type"]
        set_enum(a, "door_type", {"HINGED": "HINGED", "SLIDING": "SLIDING", "OVERHEAD": "OVERHEAD"}[t])
        setp(a, "closed_yaw", yaw)
        if t == "HINGED":
            setp(a, "open_angle_max", float(d.get("open_angle_max", 85.0)))
            setp(a, "initial_open", float(d.get("initial_open_ue", 0.0)))
            setp(a, "preferred_open_sign", int(d.get("preferred_open_sign_ue", 0)))
        elif t == "SLIDING":
            setp(a, "slide_direction", v3(d["slide_dir_ue"]))
            setp(a, "slide_travel", float(d["travel_cm"]))
            setp(a, "initial_open", float(d.get("initial_open_b", 0.0)))
        else:
            setp(a, "open_angle_max", float(d.get("open_angle_max", 88.0)))
            setp(a, "overhead_inward", v3(d["inward_dir_ue"]))
        n_doors += 1
    REPORT["counts"]["doors"] = n_doors

    # ---- props
    prop_meshes = {}
    for zone in PROP_ZONES:
        prop_meshes.update(mesh_map("/Game/World/Props/%s" % zone))
    n_props = 0
    for p in load_manifest("props_manifest.json")["props"]:
        sm = prop_meshes.get(p["mesh"])
        if sm is None:
            continue
        a = spawn(unreal.SwattableProp, p["center_ue"], (0, 0, 0), p["id"], "Props/%s" % p["zone"])
        a.get_editor_property("mesh").set_static_mesh(sm)
        if p.get("glass_mesh"):
            gsm = prop_meshes.get(p["glass_mesh"])
            if gsm is None:
                warn("prop glass mesh %s missing" % p["glass_mesh"])
            else:
                a.get_editor_property("glass_part").set_static_mesh(gsm)
        a.configure_prop(p["id"], p["category"], float(p["mass_kg"]), float(max(p["size_cm"])))
        n_props += 1
    REPORT["counts"]["props"] = n_props

    # ---- easter eggs
    eggs = load_manifest("easter_eggs_manifest.json")
    for e in eggs["eggs"]:
        mn, mx = e["min_ue"], e["max_ue"]
        c = [(mn[i] + mx[i]) * 0.5 for i in range(3)]
        a = spawn(unreal.EasterEggTrigger, c, (0, 0, 0), "Egg_" + e["id"], "Gameplay/EasterEggs")
        a.configure_egg(e["id"], e["groove"], e["dance"], v3(mn), v3(mx))
    rs = eggs.get("roborock", {}).get("spawn_ue", [837, -984, 10])
    spawn(unreal.RoborockVacuum, (rs[0], rs[1], rs[2] + 6.0), (0, 0, 90), "Roborock", "Gameplay")

    # ---- cats + selection stage + nav links + grass
    # family-room floor between the white couch and the kitchen peninsula, looking west at the TV wall and slider.
    # x=250 keeps the 2.15 m lineup camera (x~465) clear of the barstool legs at x>=490 (Blender frustum raycast).
    spawn(unreal.CatSelectionStage, (250, -1205, 10), (0, 0, 0), "CatSelectionStage", "Gameplay")
    for i, (_src, name, cid) in enumerate(CATS):
        prof = mi_by_path("/Game/Characters/Cats/%s/DA_%s" % (name, name))
        a = spawn(unreal.CatCharacter, (900, -820 + (i - 1) * 65, 30), (0, 0, 180), name, "Gameplay/Cats")
        setp(a, "cat_id", cid)
        if prof is not None:
            setp(a, "profile", prof)
    spawn(unreal.CatNavJumpLinkBuilder, (0, 0, 0), (0, 0, 0), "CatNavJumpLinks", "Gameplay")
    g = spawn(unreal.LawnGrassManager, (0, 0, 0), (0, 0, 0), "LawnGrass", "World")
    # the imported tuft (re-imported with the GLBs) - the SM_GrassTuft copy is only made once and would go stale
    tuft_imp = [m for k, m in mesh_map("/Game/World/Grass/Import").items() if k in ("GrassTuft", "grass_tuft")]
    setp(g, "tuft_mesh", tuft_imp[0] if tuft_imp else mi_by_path("/Game/World/Grass/SM_GrassTuft"))
    setp(g, "grass_material", mi_by_path("/Game/World/Grass/M_GrassTuft"))
    setp(g, "cat_world_mpc", M["mpc"])
    # source lawns carry ~4.6k blade faces / m2 (hero) - 24-blade tufts at these densities give ~1.3k / ~340 blades / m2
    setp(g, "hero_density", 55.0)
    setp(g, "neighbor_density", 14.0)

    # ---- sun (spec: FVector(0.8252,-0.1550,-0.5431).Rotation(), 1.15 deg, warm colour, RT shadows)
    sd = lighting["sun"]["ray_dir_ue"]
    rot = unreal.MathLibrary.make_rot_from_x(v3(sd))
    sun = EAS.spawn_actor_from_class(unreal.DirectionalLight, unreal.Vector(0, 0, 2000), rot)
    sun.set_actor_label("Sun_SoCal_Daylight")
    sun.set_folder_path("Lighting")
    dl = sun.get_component_by_class(unreal.DirectionalLightComponent)
    set_enum(dl, "mobility", "MOVABLE")
    dl.set_editor_property("intensity", SUN_LUX)
    col = lighting["sun"].get("color", [1.0, 0.855, 0.675])
    # bSRGB=True: LightColor is an FColor that GetColoredLightBrightness() decodes as sRGB (FLinearColor(FColor)),
    # so a linear colour must be sRGB-encoded on the way in (False stored 0.855/0.675 and read back 0.70/0.41).
    dl.set_light_color(unreal.LinearColor(col[0], col[1], col[2], 1.0), True)
    dl.set_editor_property("light_source_angle", float(lighting["sun"].get("angle_deg", 1.15)))
    set_enum(dl, "cast_raytraced_shadow", "ENABLED")
    setp(dl, "atmosphere_sun_light", False)
    setp(dl, "use_temperature", False)

    # ---- sky light from the baked lighting sky (ratio preserved: radiance x k, sun = 29 x k lux)
    lit = assets_in("/Game/World/Sky/Lighting", unreal.TextureCube)
    sky = EAS.spawn_actor_from_class(unreal.SkyLight, unreal.Vector(600, -700, 400), unreal.Rotator(0, 0, 0))
    sky.set_actor_label("SkyLight_SoCal")
    sky.set_folder_path("Lighting")
    sl = sky.get_component_by_class(unreal.SkyLightComponent)
    set_enum(sl, "mobility", "MOVABLE")
    set_enum(sl, "source_type", "SPECIFIED", "CUBEMAP")
    if lit:
        sl.set_editor_property("cubemap", lit[0])
    sl.set_editor_property("intensity", k)
    setp(sl, "source_cubemap_angle", -90.0)  # exporter equirect centre = +X_ue, UE long-lat centre = -Y_ue
    setp(sl, "real_time_capture", False)
    setp(sl, "lower_hemisphere_is_black", False)
    set_enum(sl, "cast_raytraced_shadow", "ENABLED")
    setp(sl, "samples_per_pixel", 4)

    # ---- camera-visible sky dome (the Blender world's camera-ray backdrop: gradient + clouds)
    # Lighting comes from the SkyLight (the lighting sky). Like Blender's light-path split, the dome is seen only by
    # camera rays: drawn in game but not affecting indirect lighting, so the path tracer gives it the camera mask
    # only (no GI/reflection/shadow contribution) and Lumen leaves it out of its scene. Its material is a sky
    # material, which HWRT Lumen excludes and the path tracer includes.
    sphere = unreal.load_asset("/Engine/BasicShapes/Sphere.Sphere")
    a, c = static_actor(sphere, "SkyDome", "Lighting", (600, -700, 0), (0, 0, 0), (2000, 2000, 2000))
    c.set_material(0, mi_by_path("/Game/Materials/MI_SkyDome"))
    c.set_editor_property("cast_shadow", False)
    setp(c, "visible_in_ray_tracing", True)
    setp(c, "affect_dynamic_indirect_lighting", False)
    setp(c, "affect_distance_field_lighting", False)
    setp(c, "visible_in_reflection_captures", False)
    setp(c, "visible_in_real_time_sky_captures", False)
    # The engine sphere carries a sphere body; around the whole house it would make every overlap
    # "inside" a blocking volume. The profile is what serializes (set_collision_enabled is runtime-only).
    c.set_collision_profile_name("NoCollision")
    c.set_collision_enabled(unreal.CollisionEnabled.NO_COLLISION)
    setp(c, "can_character_step_up_on", unreal.CanBeCharacterBase.ECB_NO)
    setp(c, "generate_overlap_events", False)

    # ---- post process: histogram AE inside the Blender-camera EV range, AgX-like film curve
    cams = load_manifest("cameras_manifest.json")["cameras"]
    evs = [ev100_for(c["ev_exposure"]) for c in cams]
    ppv = spawn(unreal.PostProcessVolume, (600, -700, 300), (0, 0, 0), "PP_Global", "Lighting")
    ppv.set_editor_property("unbound", True)
    s = ppv.get_editor_property("settings")
    def pp(name, value):
        try:
            s.set_editor_property("override_" + name, True)
        except Exception:  # noqa: BLE001
            pass
        try:
            s.set_editor_property(name, value)
        except Exception as e:  # noqa: BLE001
            warn("pp %s: %s" % (name, e))
    # Gameplay metering may brighten dark rooms AE_HEADROOM_EV beyond the darkest Blender camera exposure; bright
    # views stay capped at the brightest Blender camera (+2 EV there darkened the outdoors and the sky too much).
    # The audit cameras below lock their exposure to the Blender value instead. Some limit is still wanted:
    # unbounded histogram metering would lift a dark closet or a night-time room to mid-grey.
    ae_lo, ae_hi = min(evs) - 0.5 - AE_HEADROOM_EV, max(evs) + 0.5
    pp("auto_exposure_method", unreal.AutoExposureMethod.AEM_HISTOGRAM)
    pp("auto_exposure_min_brightness", ae_lo)
    pp("auto_exposure_max_brightness", ae_hi)
    pp("auto_exposure_speed_up", 2.8 * AE_SPEED_SCALE)
    pp("auto_exposure_speed_down", 2.2 * AE_SPEED_SCALE)
    pp("auto_exposure_bias", 0.0)
    # Lumen loses energy per diffuse bounce, so rooms lit by several bounces sit 0.6-1.4 EV under Cycles while the
    # path tracer matches (sun / sky decomposition, tools/graphics_audit/diag_light_split.py). Diffuse Color Boost
    # is Lumen's own compensation (surface-cache albedo raised by luminance, hue kept; the path tracer ignores it).
    # 1.5 recovers 0.3-0.55 EV; higher warms white walls (dark floors gain most and bounce brown).
    pp("lumen_diffuse_color_boost", LUMEN_DIFFUSE_COLOR_BOOST)
    if M.get("viewxf_mi") is not None:
        # Blender's view transform replaces the tonemapper (bloom, vignette, grain and the film curve live in
        # UE's tonemapper and are therefore off, as in the Cycles renders).
        wb = unreal.WeightedBlendables()
        wb.set_editor_property("array", [unreal.WeightedBlendable(1.0, M["viewxf_mi"])])
        s.set_editor_property("weighted_blendables", wb)
        pp("bloom_intensity", 0.0)
    else:
        pp("film_slope", 0.85)
        pp("film_toe", 0.55)
        pp("film_shoulder", 0.28)
        pp("color_saturation", unreal.Vector4(1.04, 1.04, 1.04, 1.0))
    ppv.set_editor_property("settings", s)
    REPORT["counts"]["ae_ev100_range"] = [ae_lo, ae_hi]

    # ---- audio reverb volumes
    def reverb(name, decay, density, diffusion, gain, hf, early, late):
        path = "/Game/Audio/Reverb/%s" % name
        r = mi_by_path(path)
        if r is None:
            r = ASSET_TOOLS.create_asset(name, "/Game/Audio/Reverb", unreal.ReverbEffect, unreal.ReverbEffectFactory())
        for prop, val in (("decay_time", decay), ("density", density), ("diffusion", diffusion), ("gain", gain),
                          ("gain_hf", hf), ("reflections_gain", early), ("late_gain", late)):
            setp(r, prop, val)
        return r
    rv_room = reverb("RV_LivingRooms", 0.75, 0.85, 0.9, 0.32, 0.8, 0.05, 1.26)
    rv_bath = reverb("RV_TiledBath", 1.25, 1.0, 1.0, 0.4, 0.89, 0.25, 1.6)
    rv_garage = reverb("RV_Garage", 1.6, 1.0, 0.7, 0.35, 0.6, 0.15, 1.4)
    rv_bed = reverb("RV_Bedrooms", 0.45, 0.6, 0.8, 0.25, 0.6, 0.03, 0.9)
    zone_boxes = {}
    for e in layout["hero_static"]:
        zb = zone_boxes.setdefault(e["zone"], [list(e["bbox_min_ue"]), list(e["bbox_max_ue"])])
        for i in range(3):
            zb[0][i] = min(zb[0][i], e["bbox_min_ue"][i])
            zb[1][i] = max(zb[1][i], e["bbox_max_ue"][i])
    def audio_volume(label, mn, mx, rv, prio, vol):
        c = [(mn[i] + mx[i]) * 0.5 for i in range(3)]
        ext = [max(10.0, (mx[i] - mn[i]) * 0.5) for i in range(3)]
        av = LIB.spawn_box_volume(unreal.AudioVolume, v3(c), v3(ext), label)
        if av is None:
            warn("audio volume %s failed" % label)
            return
        av.set_folder_path("Audio")
        rs_ = av.get_editor_property("settings")
        rs_.set_editor_property("apply_reverb", True)
        rs_.set_editor_property("reverb_effect", rv)
        rs_.set_editor_property("volume", vol)
        rs_.set_editor_property("fade_time", 0.4)
        av.set_editor_property("settings", rs_)
        av.set_editor_property("priority", float(prio))
    audio_volume("AV_House1F", [0, -1417, 10], [1220, 0, 290], rv_room, 1, 0.45)
    audio_volume("AV_House2F", [0, -1417, 290], [1220, 0, 560], rv_bed, 1, 0.4)
    if "garage" in zone_boxes:
        audio_volume("AV_Garage", zone_boxes["garage"][0], zone_boxes["garage"][1], rv_garage, 3, 0.5)
    for name, (cx, cy, z0) in {"AV_Bath1F": (40, -690, 10), "AV_HallBath2F": (90, -690, 290), "AV_MasterBath": (760, -1240, 290)}.items():
        audio_volume(name, [cx - 130, cy - 110, z0], [cx + 130, cy + 110, z0 + 270], rv_bath, 5, 0.5)

    # ---- navigation bounds (dynamic navmesh, built at runtime)
    sb = layout["shell_bbox"]
    c = [(sb["min"][0] + sb["max"][0]) * 0.5, (sb["min"][1] + sb["max"][1]) * 0.5, 300.0]
    ext = [(sb["max"][0] - sb["min"][0]) * 0.5 + 900.0, (sb["max"][1] - sb["min"][1]) * 0.5 + 900.0, 520.0]
    nv = LIB.spawn_box_volume(unreal.NavMeshBoundsVolume, v3(c), v3(ext), "NavBounds_House7931")
    if nv is not None:
        nv.set_folder_path("Navigation")

    # ---- the 25 Blender cameras (exposure-calibrated) for side-by-side comparison
    for cam in cams:
        f = v3(cam["forward_ue"])
        up = v3(cam["up_ue"])
        r = unreal.MathLibrary.make_rot_from_xz(f, up)
        ca = EAS.spawn_actor_from_class(unreal.CineCameraActor, v3(cam["pos_ue"]), r)
        ca.set_actor_label(cam["name"])
        ca.set_folder_path("Cameras")
        cc = ca.get_cine_camera_component()
        fb = cc.get_editor_property("filmback")
        fb.set_editor_property("sensor_width", float(cam.get("sensor_mm", 36.0)))
        fb.set_editor_property("sensor_height", float(cam.get("sensor_mm", 36.0)) * cam["aspect"][1] / cam["aspect"][0])
        cc.set_editor_property("filmback", fb)
        cc.set_editor_property("current_focal_length", float(cam["lens_mm"]))
        fs = cc.get_editor_property("focus_settings")
        set_enum(fs, "focus_method", "DISABLE")
        cc.set_editor_property("focus_settings", fs)
        cps = cc.get_editor_property("post_process_settings")
        e100 = ev100_for(cam["ev_exposure"])
        for name, value in (("auto_exposure_method", unreal.AutoExposureMethod.AEM_HISTOGRAM), ("auto_exposure_min_brightness", e100),
                            ("auto_exposure_max_brightness", e100), ("auto_exposure_bias", 0.0)):
            cps.set_editor_property("override_" + name, True)
            cps.set_editor_property(name, value)
        cc.set_editor_property("post_process_settings", cps)

    les.save_current_level()
    save_all()
    log("level saved:", MAP)


def stage_manifests():
    os.makedirs(DATA_DIR, exist_ok=True)
    n = 0
    for f in os.listdir(MAN):
        if f.endswith(".json") and not f.startswith("_"):
            shutil.copy2(os.path.join(MAN, f), os.path.join(DATA_DIR, f))
            n += 1
    log("staged %d manifests into Content/Data" % n)


def main():
    t0 = time.time()
    os.makedirs(LOG_DIR, exist_ok=True)
    stage_manifests()
    M = build_masters() if "materials" in STEPS else load_masters()
    if "cats" in STEPS:
        build_cats(M)
    if "world" in STEPS:
        build_world(M)
    if "collision" in STEPS:
        build_collision()
    if "level" in STEPS:
        build_level(M)
    REPORT["seconds"] = round(time.time() - t0, 1)
    with open(os.path.join(LOG_DIR, "ue_build_report.json"), "w", encoding="utf-8") as f:
        json.dump(REPORT, f, indent=1)
    log("DONE in %.1fs, %d warnings -> tools/logs/ue_build_report.json" % (time.time() - t0, len(REPORT["warnings"])))


main()
