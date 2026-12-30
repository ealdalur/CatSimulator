"""
Cat Simulator - Unreal Editor Python world builder (UE 5.9).

Run from the repository root (paths are resolved relative to this file, never hard-coded):

    <UE>/Engine/Binaries/Win64/UnrealEditor-Cmd.exe UnrealCatSim/CatSimulator.uproject ^
        -run=pythonscript -script="<repo>/tools/ue_build_world.py" -unattended -nosplash -AllowCommandletRendering

(the master materials can only be compiled with a renderer)

Optional environment variables:
    CATSIM_STEPS     comma list of: materials,cats,world,collision,level   (default: all)
    CATSIM_REIMPORT  1 = re-import GLBs even if the assets already exist   (default: 0)
    CATSIM_REIMPORT_CATS  1 = re-import only the three cat GLBs from ./Models/Cats (default: 0)
    CATSIM_PASS      build_project.bat runs the builder as passes 1, 2, ... (separate editor processes) while a pass
                     ends with "[CatBuild] CONTINUE": each pass works until it holds half the machine's RAM, and
                     the next one carries on from tools/logs/ue_build_state.json (see "passes" below). Unset = one
                     process does everything. CATSIM_PASS_BUDGET_GB overrides a pass's budget (for testing).
    CATSIM_LOWMEM    1 = passes of 40% of the RAM instead of half, and each folder's meshes are saved and unloaded
                     once they are done even without passes (build_project.bat sets it on machines with 16 GB of
                     RAM or less)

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
import sys
import time

import unreal

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)
import material_model as MM  # noqa: E402  (shared with the exporter: tools/material_model.py)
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
# import kinds that are re-imported although their assets exist (CATSIM_REIMPORT covers every kind)
REIMPORT_KINDS = {"cat"} if os.environ.get("CATSIM_REIMPORT_CATS", "0") == "1" else set()
LOWMEM = os.environ.get("CATSIM_LOWMEM", "0") == "1"

SUN_LUX = 80000.0
# Blender-unit radiance the Glass_Frosted windows add as emissive (Cycles reference ~0.86 minus what transmits)
FROST_DAYLIGHT_GLOW = 0.65
LUMEN_DIFFUSE_COLOR_BOOST = 1.5
AE_HEADROOM_EV = 2.0  # gameplay auto-exposure may brighten dark rooms this far beyond the darkest Blender camera
AE_SPEED_SCALE = 2.0  # gameplay auto-exposure adaptation speed (x the original 2.8 up / 2.2 down EV/s)
REPORT = {"steps": sorted(STEPS), "warnings": [], "errors": [], "alignment": {}, "counts": {}, "memory": {"lowmem": LOWMEM}}

EAL = unreal.EditorAssetLibrary
LIB = unreal.CatEditorLibrary
ASSET_TOOLS = unreal.AssetToolsHelpers.get_asset_tools()


def log(*a):
    unreal.log_warning("[CatBuild] " + " ".join(str(x) for x in a))


def warn(msg):
    REPORT["warnings"].append(msg)
    log("WARN", msg)


def error(msg):
    """A problem that leaves the world broken: recorded, and the build stops before the map is saved
    (build_project.bat prints these lines)."""
    REPORT["errors"].append(msg)
    log("ERROR", msg)


# ---- memory: logged after every import and folder, so a log shows where the peak is ------------------------------
try:
    import ctypes
    from ctypes import wintypes

    class _ProcMem(ctypes.Structure):
        _fields_ = [("cb", wintypes.DWORD), ("PageFaultCount", wintypes.DWORD), ("PeakWorkingSetSize", ctypes.c_size_t),
                    ("WorkingSetSize", ctypes.c_size_t), ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
                    ("QuotaPagedPoolUsage", ctypes.c_size_t), ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
                    ("QuotaNonPagedPoolUsage", ctypes.c_size_t), ("PagefileUsage", ctypes.c_size_t),
                    ("PeakPagefileUsage", ctypes.c_size_t), ("PrivateUsage", ctypes.c_size_t)]

    class _SysMem(ctypes.Structure):
        _fields_ = [("dwLength", wintypes.DWORD), ("dwMemoryLoad", wintypes.DWORD), ("ullTotalPhys", ctypes.c_ulonglong),
                    ("ullAvailPhys", ctypes.c_ulonglong), ("ullTotalPageFile", ctypes.c_ulonglong),
                    ("ullAvailPageFile", ctypes.c_ulonglong), ("ullTotalVirtual", ctypes.c_ulonglong),
                    ("ullAvailVirtual", ctypes.c_ulonglong), ("ullAvailExtendedVirtual", ctypes.c_ulonglong)]

    _K32 = ctypes.WinDLL("kernel32", use_last_error=True)
    _K32.GetCurrentProcess.restype = wintypes.HANDLE
    _K32.K32GetProcessMemoryInfo.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD]
    _K32.GlobalMemoryStatusEx.argtypes = [ctypes.c_void_p]
except Exception:  # noqa: BLE001
    _K32 = None

GB = 1024.0 ** 3


def _meminfo():
    """(this process's memory counters, the system's memory status), or None where Windows can't be asked."""
    if _K32 is None:
        return None
    pm = _ProcMem()
    pm.cb = ctypes.sizeof(_ProcMem)
    sm = _SysMem()
    sm.dwLength = ctypes.sizeof(_SysMem)
    if not _K32.K32GetProcessMemoryInfo(_K32.GetCurrentProcess(), ctypes.byref(pm), pm.cb) or not _K32.GlobalMemoryStatusEx(ctypes.byref(sm)):
        return None
    return pm, sm


def mem(tag):
    """Log the editor's memory (working set, peak, private commit) and the system's free RAM and commit."""
    info = _meminfo()
    if info is None:
        return
    pm, sm = info
    m = REPORT["memory"]
    m["peak_working_set_gb"] = round(max(m.get("peak_working_set_gb", 0.0), pm.PeakWorkingSetSize / GB), 2)
    m["peak_private_gb"] = round(max(m.get("peak_private_gb", 0.0), pm.PrivateUsage / GB), 2)
    m["min_free_ram_gb"] = round(min(m.get("min_free_ram_gb", 1e9), sm.ullAvailPhys / GB), 2)
    m["min_free_commit_gb"] = round(min(m.get("min_free_commit_gb", 1e9), sm.ullAvailPageFile / GB), 2)
    log("memory %s: editor %.1f GB (peak %.1f, committed %.1f); system free RAM %.1f of %.1f GB, free commit %.1f GB"
        % (tag, pm.WorkingSetSize / GB, pm.PeakWorkingSetSize / GB, pm.PrivateUsage / GB,
           sm.ullAvailPhys / GB, sm.ullTotalPhys / GB, sm.ullAvailPageFile / GB))


# ---- passes: build_project.bat runs the builder as a series of editor processes ----------------------------------
# Building a mesh (Nanite data, distance field, Lumen cards) leaves memory behind that no unload, garbage collection,
# rendered frame or other allocator gives back: about 3 GB for each neighbourhood chunk, 46 GB for a whole reimport.
# Only the end of the process frees it. So the work is done in units (one GLB's content, a mesh at a time), and once
# this process holds more than its budget it saves everything, records what is done in tools/logs/ue_build_state.json
# and exits with "[CatBuild] CONTINUE"; build_project.bat then starts the next pass, which carries on from there.
# Run by hand (no CATSIM_PASS), everything happens in one process.
PASS = int(os.environ.get("CATSIM_PASS", "0") or 0)
UNLOAD = LOWMEM or PASS > 0  # save and unload each folder once it is done
STATE_FILE = os.path.join(LOG_DIR, "ue_build_state.json")
STATE = {"done": [], "imported": [], "items": {}, "acc": {}, "seconds": 0.0}
PASS_WORK = 0  # units and meshes this process has worked on
BUDGET_GB = None  # set by main()
LEVEL_NEED_GB = 5.0  # what assembling the level adds (it loads every mesh)
IMPORT_NEED_PER_MB = 0.012  # GB an import holds per MB of GLB, at its peak


class NextPass(Exception):
    """Raised between two units of work once this pass is over its memory budget."""


def pass_budget_gb():
    """The private memory one pass may hold: half of the machine's RAM, 40% in low-memory mode (which leaves room
    for an integrated GPU's share), at least 4 GB. None when the builder runs as a single process."""
    info = _meminfo()
    if PASS <= 0 or info is None:
        return None
    if os.environ.get("CATSIM_PASS_BUDGET_GB"):
        return float(os.environ["CATSIM_PASS_BUDGET_GB"])  # testing: another machine's budget
    return max(4.0, info[1].ullTotalPhys / GB * (0.4 if LOWMEM else 0.5))


def checkpoint(need_gb=0.0):
    """Before a unit of work: hand the rest of the build to a fresh process once this one has done some work and
    the next unit (need_gb: what it is expected to add) would take it over its budget."""
    if BUDGET_GB is None or PASS_WORK == 0:
        return
    info = _meminfo()
    if info is not None and info[0].PrivateUsage / GB + need_gb > BUDGET_GB:
        raise NextPass("%.1f GB held + %.1f GB expected > %.1f GB budget" % (info[0].PrivateUsage / GB, need_gb, BUDGET_GB))


def worked():
    global PASS_WORK
    PASS_WORK += 1


def unit(name, need_gb=0.0):
    """True when the named unit of work is still to be done (an earlier pass may have done it); checkpoints first."""
    if name in STATE["done"]:
        return False
    checkpoint(need_gb)
    return True


def unit_done(name):
    STATE["done"].append(name)
    worked()


def each_mesh(name, folder):
    """A unit's static meshes as (mesh name, mesh), loaded one at a time and skipping those an earlier pass did.
    Checkpoints before each one, so a pass can end between two meshes of the same folder."""
    done = STATE["items"].setdefault(name, [])
    for pth in static_mesh_paths(folder):
        key = strip_prefix(pth.rsplit(".", 1)[-1])
        if key in done:
            continue
        checkpoint()
        sm = EAL.load_asset(pth)
        if isinstance(sm, unreal.StaticMesh):
            yield key, sm
        sm = None
        done.append(key)
        worked()


def _asset_path(a):
    return a if a is None or isinstance(a, str) else a.get_path_name()


def save_state():
    """Everything the next pass needs: the units done, the report so far and the texture / material caches."""
    s = dict(STATE, report=REPORT, mat_report=MAT_REPORT, phys_report=PHYS_REPORT, no_desc=sorted(_NO_DESC),
             tex={json.dumps(list(k)): _asset_path(v) for k, v in _TEX.items()},
             bmi={json.dumps(list(k)): [_asset_path(mi), info] for k, (mi, info) in _BMI.items()})
    with open(STATE_FILE, "w", encoding="utf-8") as f:
        json.dump(s, f)


def load_state():
    with open(STATE_FILE, encoding="utf-8") as f:
        s = json.load(f)
    for k in STATE:
        STATE[k] = s[k]
    REPORT.clear()
    REPORT.update(s["report"])
    MAT_REPORT.update(s["mat_report"])
    PHYS_REPORT.extend(s["phys_report"])
    _NO_DESC.update(s["no_desc"])
    # assets made by earlier passes are cached by path and loaded when first needed
    _TEX.update({tuple(json.loads(k)): v for k, v in s["tex"].items()})
    _BMI.update({tuple(json.loads(k)): (v[0], v[1]) for k, v in s["bmi"].items()})


def release_meshes(folder, tag=None):
    """Save the folder and unload its static meshes (their import data, mesh descriptions, render and GPU buffers)
    once the caller has dropped its references to them. The editor marks loaded assets standalone, so a garbage
    collection alone never frees them. Later steps load what they need back from disk."""
    if UNLOAD:
        EAL.save_directory(folder, only_if_is_dirty=True, recursive=True)
        pkgs = [pk for pk in (unreal.find_package(pth.split(".")[0]) for pth in static_mesh_paths(folder)) if pk]
        if pkgs:
            try:
                unreal.EditorLoadingAndSavingUtils.unload_packages(pkgs)
            except Exception as e:  # noqa: BLE001
                log("  could not unload %s: %s" % (folder, e))
        pkgs = None
        unreal.SystemLibrary.collect_garbage()
    mem(tag or folder)


def mesh_folders(root):
    """The folders under root that directly hold static meshes (for working through a big tree a folder at a time)."""
    return sorted(set(pth.rsplit("/", 1)[0] for pth in static_mesh_paths(root)))


def check_meshes(what, expected, found, folders):
    """Every mesh a manifest names must be in the imported content. Reports the missing names next to what the
    import produced instead, so a naming difference or an empty import is visible from the console alone."""
    missing = [n for n in expected if n not in found]
    if not missing:
        return
    extra = sorted(n for n in found if n not in set(expected))
    error("%d of %d %s meshes not imported, e.g. %s" % (len(missing), len(expected), what, ", ".join(missing[:5])))
    for f in folders:
        names = sorted(strip_prefix(p.split(".")[-1]) for p in static_mesh_paths(f))
        error("  %s holds %d static meshes%s" % (f, len(names), (", e.g. " + ", ".join(names[:5])) if names else ""))
    if extra:
        error("  imported meshes the manifest does not name: %d, e.g. %s" % (len(extra), ", ".join(extra[:8])))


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
        # glTF COLOR_0 (the fur cards' coat colour, CatFurCards multiplies it in): keep it, never ignore it
        set_enum(common, "vertex_color_import_option", "REPLACE")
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
    meshes = len(static_mesh_paths(dest)) if kind == "static" else 0
    log("imported", os.path.relpath(src, REPO), "->", dest, "ok=%s" % ok, "%d assets" % len(assets),
        "(%d static meshes)" % meshes if kind == "static" else "", "%.1fs" % (time.time() - t0))
    if kind == "static" and meshes == 0:
        error("importing %s produced no static meshes (ok=%s, %d other assets)" % (os.path.relpath(src, REPO), ok, len(assets)))
    return assets


def static_mesh_paths(folder):
    """Static mesh assets under a folder, from the asset registry (nothing is loaded)."""
    out = []
    if not EAL.does_directory_exist(folder):
        return out
    for path in EAL.list_assets(folder, recursive=True, include_folder=False):
        ad = EAL.find_asset_data(path)
        try:
            cls = str(ad.asset_class_path.get_editor_property("asset_name"))
        except Exception:  # noqa: BLE001
            cls = str(getattr(ad, "asset_class", ""))
        if cls == "StaticMesh":
            out.append(path)
    return out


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


# hero doors (exporter lists) and door rigs (Empties with `cat_door` in the .blend)
DOOR_RIGS = "/Game/World/DoorRigs"
DOOR_FOLDERS = ["/Game/World/Doors", DOOR_RIGS]


def mesh_map(folder):
    # only the static meshes are loaded (found in the asset registry): loading the whole folder to filter by class
    # also pulled every imported texture and material of the GLB into memory
    out = {}
    for pth in static_mesh_paths(folder):
        m = EAL.load_asset(pth)
        if isinstance(m, unreal.StaticMesh):
            out[strip_prefix(m.get_name())] = m
    return out


IMPORT_SOURCES = {}  # content folder -> GLB it was imported from (glTF factors for the FabricSheen instances)


def ensure_import(src, dest, kind, skeleton=None):
    IMPORT_SOURCES[dest] = src
    if dest in STATE["imported"]:
        return  # an earlier pass of this build
    reimport = REIMPORT or kind in REIMPORT_KINDS
    if reimport or not EAL.does_directory_exist(dest) or not EAL.list_assets(dest, recursive=True, include_folder=False):
        if os.path.isfile(src):
            checkpoint(os.path.getsize(src) / 1048576.0 * IMPORT_NEED_PER_MB)
        if reimport:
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
        release_meshes(dest, "after importing " + os.path.basename(src))
        worked()
    STATE["imported"].append(dest)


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
    "furcards": ("/Game/Materials/M_CatFurCards", MK.CAT_FUR_CARDS),
    "furstrands": ("/Game/Materials/M_CatFurStrands", MK.CAT_FUR_STRANDS),
    "furshell": ("/Game/Materials/M_CatFurShell", MK.CAT_FUR_SHELL),
    "eye": ("/Game/Materials/M_CatEye", MK.CAT_EYE),
    "paint": ("/Game/Materials/M_VehiclePaint", MK.VEHICLE_PAINT),
    "grass": ("/Game/Materials/M_GrassTuft_Master", MK.GRASS_TUFT),
    "ring": ("/Game/UI/M_LandingRing", MK.LANDING_RING),
    "tuft": ("/Game/FX/M_FurTuft", MK.FUR_TUFT),
    "opaque": ("/Game/Materials/M_OpaqueTextured", MK.OPAQUE_TEXTURED),
    "fabric": ("/Game/Materials/M_FabricSheen", MK.FABRIC_SHEEN),
    "principled": ("/Game/Materials/M_BlenderPrincipled", MK.PRINCIPLED),
    "sky": ("/Game/Materials/M_SkyDome", MK.SKY_DOME),
    "viewxf": ("/Game/PostProcess/M_CatViewTransform", MK.VIEW_TRANSFORM),
    "furdenoise": ("/Game/PostProcess/M_CatFurDenoise", MK.CAT_FUR_DENOISE),
}
PHYS = MM.PHYS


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
    # Diffusing panes (rough transmission + a Translucent lobe; the parent of those Blender materials' instances):
    # Cycles' Translucent BSDF makes them a bright daylight-lit sheet from indoors (Cam_20: median radiance 0.86 in Blender units), which neither UE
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
    unreal.MaterialEditingLibrary.update_material_instance(out["frosted_window"])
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
            "sheen": ext.get("KHR_materials_sheen"),
            "alpha_mode": m.get("alphaMode", "OPAQUE"),
            "extras": m.get("extras") or {},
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
        # --- materials, routed by the glTF material data: sheen -> Cloth, clearcoat -> ClearCoat, else textured lit
        mats = list(skm.get_editor_property("materials"))
        shell_slots = []
        for i, sm in enumerate(mats):
            src = sm.get_editor_property("material_interface")
            slot = str(sm.get_editor_property("material_slot_name"))
            g = gltf_mats.get(slot) or (gltf_mats.get(src.get_name()) if src else None)
            if g is None or src is None:
                warn("%s: slot %s has no glTF material" % (name, slot))
                continue
            # untextured (whiskers: a constant colour) -> plain textured-lit master, as the earlier builds routed them;
            # alpha-cut (fur cards: glTF alphaMode BLEND / MASK) -> the fur-card master, whatever else the slot has;
            # fur shells (tools/cats/shells.py tags the materials: extras cat_fur = "shell" for the layers, "base" for
            # layer 0, the furred coat itself) -> the shell master
            fur = g["extras"].get("cat_fur")
            shell = fur == "shell"
            parent = (M["furshell"] if fur in ("shell", "base") else M["furcards"] if g["alpha_mode"] != "OPAQUE" else
                      M["cloth"] if g["sheen"] is not None else M["eye"] if g["clearcoat"] is not None
                      else M["coatspec"] if g["base_tex"] else M["opaque"])
            mi = LIB.make_instance_from(src, parent, "%s/MI_%s" % (dest, slot))
            apply_gltf_material(mi, g, dest, name)
            unreal.MaterialEditingLibrary.update_material_instance(mi)
            sm.set_editor_property("material_interface", mi)
            mats[i] = sm
            if shell:
                shell_slots.append(i)
        skm.set_editor_property("materials", mats)
        # the shells are raster-only: no shadow (layer 0, the coat under them, casts it) and not in the ray-tracing scene (a
        # skinned mesh is rebuilt there every frame, every Lumen ray into the cat tests all layers: ~3 ms); the path
        # tracer shows the strand groom instead (Models/Cats/<cat>.fur, bound below, worn in the path tracer only)
        for i in shell_slots:
            n = LIB.set_skeletal_slot_flags(skm, i, False, False)
            log("cat", name, "fur shells in slot", i, "- raster only (no shadow, no ray tracing) on", n, "section(s)")
        REPORT["alignment"]["fur_shells_" + name] = len(shell_slots)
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
        # --- strand fur: Models/Cats/<cat>.fur (tools/cats/groom.py) -> Groom + its binding to this mesh
        fur_src = os.path.join(CATS_SRC, src_name + ".fur")
        groom = binding = None
        if os.path.isfile(fur_src):
            groom = LIB.import_cat_fur(fur_src, "%s/GR_%s_Fur" % (dest, name), M["furstrands"])
            binding = LIB.bind_cat_fur(groom, skm, "%s/GB_%s_Fur" % (dest, name)) if groom else None
            if groom is None or binding is None:
                warn("%s: fur %s did not import / bind" % (name, fur_src))
        prof = LIB.build_cat_profile(cid, "%s/DA_%s" % (dest, name), skm, anims, dest)
        prof.set_editor_property("fur", groom)
        prof.set_editor_property("fur_binding", binding)
        prof.set_editor_property("shell_fur", bool(shell_slots))
        REPORT["alignment"]["fur_" + name] = (groom.get_path_name() if groom else None)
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


def is_body_paint(name):
    """Same rule as the exporter: strip the template '_paint_<hex>' suffix, then require 'car paint'."""
    base = re.sub(r"_paint_[0-9A-Fa-f]{6}$", "", name)
    return re.search(r"car\s*paint", base, re.I) is not None


LUMEN_CARDS = 32  # engine maximum (MeshCardRepresentation MaxCardsPerMesh); the default 12 left surface-cache holes


def set_lumen_cards(sm, cards=LUMEN_CARDS):
    """Raise the mesh's Lumen card budget (rebuilds the mesh only when the value changes). C++ helper: the
    StaticMeshEditorSubsystem is not available in commandlets."""
    try:
        return 1 if LIB.set_max_lumen_mesh_cards(sm, cards) else 0
    except Exception as e:  # noqa: BLE001
        warn("lumen cards %s: %s" % (sm.get_name(), e))
    return 0


# ------------------------------------------------------------------------------------------------
# Materials from Manifests/_materials.json (the exporter's reading of the Blender node trees)
#
# Every mesh slot gets a material instance built from the Blender material's own data. The master and its
# settings follow from the shading properties alone - which lobes the camera ray sees (Principled, Translucent,
# Transparent, Glass, Glossy, Emission), their weights and masks, transmission / roughness / sheen / coat / alpha,
# the volume, and what shadow and bounce rays see (Cycles Light Path tricks). Names are never interpreted.
# ------------------------------------------------------------------------------------------------
_MATS = None
_TEX = {}
_BMI = {}
_NO_DESC = set()
MAT_REPORT = {}
PHYS_REPORT = []
TEX_DIR = "/Game/Textures/Blender"
BMI_DIR = "/Game/Materials/Blender"


def mat_manifest():
    global _MATS
    if _MATS is None:
        try:
            d = load_manifest("_materials.json")
        except (OSError, ValueError) as e:
            warn("no _materials.json (%s): run the exporter; meshes keep their Interchange materials" % e)
            d = {"materials": {}, "textures": {}}
        d["by_key"] = {}
        for k, v in d["materials"].items():
            d["by_key"].setdefault(_matkey(k), (k, v))
        _MATS = d
    return _MATS


def material_desc(slot_name):
    """(Blender material name, description) for a mesh slot name (Interchange keeps the glTF material name)."""
    m = mat_manifest()
    for n in (slot_name, strip_prefix(slot_name)):
        if n in m["materials"]:
            return n, m["materials"][n]
    return m["by_key"].get(_matkey(strip_prefix(slot_name)), (None, None))


def texture_asset(tid, role, extension=None, interpolation=None):
    """UE texture for a _materials.json texture id. role: color (sRGB) | data (linear) | normal. The exporter already
    wrote a file whose encoding matches the role (Cycles' decode applied), so only the asset flags differ."""
    t = mat_manifest()["textures"].get(tid)
    if t is None:
        return None
    srgb, normal = role == "color", role == "normal"
    key = (t["file"], srgb, normal)
    if key in _TEX:
        if isinstance(_TEX[key], str):  # made by an earlier pass
            _TEX[key] = mi_by_path(_TEX[key])
        return _TEX[key]
    stem = os.path.splitext(os.path.basename(t["file"]))[0]
    name = "T_" + re.sub(r"[^A-Za-z0-9_]", "_", stem)[:80] + ("" if srgb else "_L") + ("_N" if normal else "")
    path = TEX_DIR + "/" + name
    tex = None if REIMPORT else mi_by_path(path)
    if tex is None:
        src = os.path.join(RAW, t["file"])
        if not os.path.isfile(src):
            warn("texture file missing: %s" % t["file"])
            _TEX[key] = None
            return None
        task = unreal.AssetImportTask()
        task.set_editor_property("filename", src)
        task.set_editor_property("destination_path", TEX_DIR)
        task.set_editor_property("destination_name", name)
        task.set_editor_property("automated", True)
        task.set_editor_property("replace_existing", True)
        task.set_editor_property("save", False)
        ASSET_TOOLS.import_asset_tasks([task])
        tex = mi_by_path(path)
        if tex is None:
            warn("texture import failed: %s" % t["file"])
            _TEX[key] = None
            return None
        REPORT["counts"]["textures_imported"] = REPORT["counts"].get("textures_imported", 0) + 1
    want = dict(srgb=srgb, flip_green_channel=normal,
                compression_settings=unreal.TextureCompressionSettings.TC_NORMALMAP if normal else (
                    unreal.TextureCompressionSettings.TC_DEFAULT if srgb else unreal.TextureCompressionSettings.TC_MASKS))
    if extension in ("EXTEND", "CLIP"):
        want.update(address_x=unreal.TextureAddress.TA_CLAMP, address_y=unreal.TextureAddress.TA_CLAMP)
    if interpolation == "Closest":
        want["filter"] = unreal.TextureFilter.TF_NEAREST
    changed = False
    for k, v in want.items():
        if tex.get_editor_property(k) != v:
            tex.set_editor_property(k, v)
            changed = True
    if changed:
        EAL.save_loaded_asset(tex)
    _TEX[key] = tex
    return tex


def _ue_value(v):
    return unreal.LinearColor(*(list(v) + [1.0] * 4)[:4]) if isinstance(v, (list, tuple)) else float(v)


def apply_params(mi, spec_part, what):
    """Set scalar / vector / texture / switch parameters of an instance from a material_model spec (or twin)."""
    MEL = unreal.MaterialEditingLibrary
    for k, v in (spec_part.get("scalar") or {}).items():
        MEL.set_material_instance_scalar_parameter_value(mi, k, float(v))
    for k, v in (spec_part.get("vector") or {}).items():
        MEL.set_material_instance_vector_parameter_value(mi, k, _ue_value(v))
    for k, t in (spec_part.get("texture") or {}).items():
        tex = texture_asset(t["tid"], t["role"], t.get("extension"), t.get("interpolation"))
        if tex is None:
            warn("%s: texture %s for %s unavailable" % (what, t["tid"], k))
            continue
        MEL.set_material_instance_texture_parameter_value(mi, k, tex)
    for k, v in (spec_part.get("switch") or {}).items():
        MEL.set_material_instance_static_switch_parameter_value(mi, k, bool(v))


MASTER_KEY = {"water": "water", "glass": "glass", "frosted": "frosted", "frosted_diffusing": "frosted_window",
              "translucent_sheet": "foliage", "fabric": "fabric", "principled": "principled"}


def blender_material(name, desc, M, vehicle=False):
    """The material instance for a Blender material (one per material and context, cached). Returns (instance, info).
    vehicle: the slot is on a vehicle mesh (material_model: vehicle glass calibration)."""
    if (name, vehicle) in _BMI:
        mi, info = _BMI[(name, vehicle)]
        if isinstance(mi, str):  # made by an earlier pass
            _BMI[(name, vehicle)] = (mi_by_path(mi), info)
        return _BMI[(name, vehicle)]
    import zlib
    # Emission in the sun's units (SUN_LUX / sun strength, ~2760x): Blender radiance 1 = a white wall under a sun of
    # strength pi, as Cycles renders it (the glTF import of the earlier builds kept 1x, which left the lamps unlit)
    k = SUN_LUX / load_manifest("lighting_manifest.json")["sun"]["strength_w_m2"]
    spec = MM.material_spec(name, desc, mat_manifest()["textures"], k, vehicle)
    tag = name + ("|vehicle" if vehicle else "")
    if spec.master == "imported":
        # keep the mesh's own imported material (see material_model.material_spec, HYBRID notes)
        info = dict(spec.as_dict(), path=None, two_sided=spec.two_sided, vehicle=vehicle)
        MAT_REPORT[tag] = info
        PHYS_REPORT.append(spec.phys_info)
        REPORT["counts"]["blender_mi_imported"] = REPORT["counts"].get("blender_mi_imported", 0) + 1
        _BMI[(name, vehicle)] = (None, info)
        return _BMI[(name, vehicle)]
    path = "%s/MI_%s_%08x" % (BMI_DIR, re.sub(r"[^A-Za-z0-9_]", "_", name)[:50], zlib.crc32(tag.encode("utf-8")))
    mi = LIB.make_instance_from(None, M[MASTER_KEY[spec.master]], path)
    apply_params(mi, spec.as_dict(), name)
    if spec.overrides:
        o = spec.overrides
        LIB.set_instance_overrides(mi, getattr(unreal.BlendMode, "BLEND_" + o["blend"]).value, o["two_sided"],
                                   getattr(unreal.MaterialShadingModel, "MSM_" + o["shading"]).value, o["clip"])
    else:
        # a surface Blender draws from both sides (no backface culling) on the one-sided fabric master: only the
        # two-sided override, as the earlier builds took it from the glTF doubleSided flag (the other masters were
        # instanced without a source and keep their own sidedness). Written either way: re-instancing an existing
        # asset keeps its base property overrides.
        both = spec.master == "fabric" and spec.two_sided
        bpo = mi.get_editor_property("base_property_overrides")
        bpo.set_editor_property("override_two_sided", both)
        bpo.set_editor_property("two_sided", both)
        mi.set_editor_property("base_property_overrides", bpo)
    if spec.twin is not None and M.get("frosted_pt") is not None:
        # path-tracer twin (UCatGraphicsSubsystem swaps "<MI>_PT" in for path-traced captures)
        twin = LIB.make_instance_from(None, M["frosted_pt"], path + "_PT")
        apply_params(twin, spec.twin, name + " (PT twin)")
        unreal.MaterialEditingLibrary.update_material_instance(twin)
    unreal.MaterialEditingLibrary.update_material_instance(mi)
    pm = M["phys"].get(spec.phys) if spec.phys else None
    if pm is not None:
        try:
            mi.set_editor_property("phys_material", pm)
        except Exception:  # noqa: BLE001
            pass
    info = dict(spec.as_dict(), path=path, two_sided=spec.two_sided, vehicle=vehicle)
    MAT_REPORT[tag] = info
    PHYS_REPORT.append(spec.phys_info)
    REPORT["counts"]["blender_mi_" + spec.master] = REPORT["counts"].get("blender_mi_" + spec.master, 0) + 1
    _BMI[(name, vehicle)] = (mi, info)
    return _BMI[(name, vehicle)]


def original_slot_material(sm, slot, current):
    """The Interchange-imported material for a slot (<mesh root>/Materials/<slot>), so a rebuild without reimport
    restores it after an earlier build assigned an instance."""
    parts = sm.get_path_name().split(".")[0].split("/")
    for depth in range(len(parts) - 1, 2, -1):
        cand = "/".join(parts[:depth]) + "/Materials/" + slot
        if EAL.does_asset_exist(cand):
            m = EAL.load_asset(cand)
            if m is not None:
                return m
    return current


def remap_mesh_materials(sm, M, vehicle_paint_names=None):
    """Assign every slot the instance built from its Blender material description (_materials.json)."""
    slots, mats = [], []
    no_shadow = []
    for i, st in enumerate(sm.get_editor_property("static_materials")):
        mi = st.get_editor_property("material_interface")
        slot = str(st.get_editor_property("material_slot_name"))
        new = None
        if vehicle_paint_names and any(p.lower() in slot.lower() for p in vehicle_paint_names):
            new = M["paint"]
        else:
            name, desc = material_desc(slot)
            if desc is None and mi is not None:
                name, desc = material_desc(mi.get_name())
            if desc is not None:
                new, info = blender_material(name, desc, M, vehicle_paint_names is not None)
                if new is None:
                    new = original_slot_material(sm, slot, mi)
                if info.get("no_shadow"):
                    no_shadow.append(i)
            elif slot not in _NO_DESC:
                _NO_DESC.add(slot)
                warn("no _materials.json entry for slot %s (%s): Interchange material kept" % (slot, sm.get_name()))
        if new is not None and new != mi:
            slots.append(i)
            mats.append(new)
    # all slots in one rebuild (set_material rebuilds the mesh for every slot)
    changed = LIB.set_materials(sm, slots, mats) if slots else 0
    if no_shadow:
        # shadow rays pass these surfaces in Cycles (Light Path -> Transparent): no raster shadow either
        n = LIB.set_material_sections_cast_shadow(sm, no_shadow, False)
        log("  sections without shadow:", sm.get_name(), no_shadow, "changed", n)
    return changed


def write_material_reports():
    with open(os.path.join(LOG_DIR, "ue_material_report.json"), "w", encoding="utf-8") as f:
        json.dump(dict(sorted(MAT_REPORT.items())), f, indent=1)
    diff = [r for r in PHYS_REPORT if r["differs_from_name"]]
    with open(os.path.join(LOG_DIR, "physics_surface_report.json"), "w", encoding="utf-8") as f:
        json.dump(dict(total=len(PHYS_REPORT), differs_from_name=len(diff), by_how={
            h: sum(1 for r in PHYS_REPORT if r["how"].split(" (")[0] == h) for h in ("data", "data + name tie-break")},
            disagreements=diff, all=PHYS_REPORT), f, indent=1)
    log("materials from _materials.json: %d instances; physics surfaces: %d, %d differ from the name keywords"
        % (len(MAT_REPORT), len(PHYS_REPORT), len(diff)))


def check_bounds(sm, mn, mx, tag):
    b = sm.get_bounding_box()
    # manifest bounds are (100x, -100y, 100z) of Blender min/max, so Y may be swapped
    mn, mx = [min(a, c) for a, c in zip(mn, mx)], [max(a, c) for a, c in zip(mn, mx)]
    err = max(abs(b.min.x - mn[0]), abs(b.min.y - mn[1]), abs(b.min.z - mn[2]),
              abs(b.max.x - mx[0]), abs(b.max.y - mx[1]), abs(b.max.z - mx[2]))
    REPORT["alignment"].setdefault(tag, []).append(round(err, 3))
    return err


def mesh_names(folders):
    """The static mesh names in some folders, from the asset registry (nothing is loaded)."""
    return set(strip_prefix(pth.rsplit(".", 1)[-1]) for f in folders for pth in static_mesh_paths(f))


def build_world(M):
    """Imports and prepares the world's meshes a GLB at a time (one unit each, see "passes" above)."""
    layout = load_manifest("_hero_layout.json")
    inst = load_manifest("_instances.json")
    acc = STATE["acc"]
    mem("world start")
    # ---- hero zones
    hero_entry = {e["mesh"]: e for e in layout["hero_static"]}
    for zone, folder in HERO_FOLDERS.items():
        u = "hero:" + zone
        if not unit(u):
            continue
        ensure_import(os.path.join(RAW, "Hero", "hero_%s.glb" % zone), folder, "static")
        for name, sm in each_mesh(u, folder):
            e = hero_entry.get(name)
            if e is None:
                continue
            acc["hero_worst"] = max(acc.get("hero_worst", 0.0), check_bounds(sm, e["bbox_min_ue"], e["bbox_max_ue"], "hero_bbox_err"))
            remap_mesh_materials(sm, M)
            REPORT["counts"]["lumen_cards_raised"] = REPORT["counts"].get("lumen_cards_raised", 0) + set_lumen_cards(sm)
        sm = None
        release_meshes(folder)
        unit_done(u)
    # ---- doors / props
    if unit("doors"):
        ensure_import(os.path.join(RAW, "Doors", "doors_hero.glb"), "/Game/World/Doors", "static")
        rigs_glb = os.path.join(RAW, "Doors", "doors_rigs.glb")
        if os.path.exists(rigs_glb):
            # door rigs read from the .blend data (neighbourhood doors, gates, sliders, garage doors); their own folder,
            # because ensure_import imports one GLB per destination
            ensure_import(rigs_glb, DOOR_RIGS, "static")
        for folder in DOOR_FOLDERS:
            for _, sm in each_mesh("doors", folder):
                remap_mesh_materials(sm, M)
                set_lumen_cards(sm)
            sm = None
            release_meshes(folder)
        unit_done("doors")
    props = load_manifest("props_manifest.json")["props"]
    prop_names = set(p["mesh"] for p in props)
    for zone in PROP_ZONES:
        u, folder = "props:" + zone, "/Game/World/Props/%s" % zone
        if not unit(u):
            continue
        ensure_import(os.path.join(RAW, "Props", "props_%s.glb" % zone), folder, "static")
        for name, sm in each_mesh(u, folder):
            if name not in prop_names:
                continue
            b = sm.get_bounding_box()
            c = [(b.min.x + b.max.x) * 0.5, (b.min.y + b.max.y) * 0.5, (b.min.z + b.max.z) * 0.5]
            acc["props_worst"] = max(acc.get("props_worst", 0.0), max(abs(x) for x in c))
            remap_mesh_materials(sm, M)
            set_lumen_cards(sm)
        sm = None
        release_meshes(folder)
        unit_done(u)
    # ---- neighbourhood + vehicles + grass + sky
    chunk_entry = {c["mesh"]: c for c in inst["nb_chunks"]}
    for i in range(nb_chunk_files()):
        u, folder = "chunks:%02d" % i, "/Game/World/NeighborhoodInstances/Chunks/%02d" % i
        if not unit(u):
            continue
        ensure_import(os.path.join(RAW, "Instances", "nb_chunks_%02d.glb" % i), folder, "static")
        for name, sm in each_mesh(u, folder):
            c = chunk_entry.get(name)
            if c is None:
                continue
            acc["chunks_worst"] = max(acc.get("chunks_worst", 0.0), check_bounds(sm, c["bbox_min_ue"], c["bbox_max_ue"], "chunk_bbox_err"))
            remap_mesh_materials(sm, M)
        sm = None
        release_meshes(folder)
        unit_done(u)
    if unit("ism"):
        folder = "/Game/World/NeighborhoodInstances/ISM"
        ensure_import(os.path.join(RAW, "Instances", "nb_instanced.glb"), folder, "static")
        for _, sm in each_mesh("ism", folder):
            remap_mesh_materials(sm, M)
        sm = None
        release_meshes(folder)
        unit_done("ism")
    if unit("vehicles"):
        folder = "/Game/World/NeighborhoodInstances/Vehicles"
        ensure_import(os.path.join(RAW, "Instances", "vehicles.glb"), folder, "static")
        paths = {strip_prefix(pth.rsplit(".", 1)[-1]): pth for pth in static_mesh_paths(folder)}
        done = STATE["items"].setdefault("vehicles", [])
        for n, v in enumerate(inst["veh"]):
            if n in done or v["mesh"] not in paths:
                continue
            checkpoint()
            sm = EAL.load_asset(paths[v["mesh"]])
            if isinstance(sm, unreal.StaticMesh):
                remap_mesh_materials(sm, M, [p for p in (v.get("paint_material_names") or []) if is_body_paint(p)])
            sm = None
            done.append(n)
            worked()
        release_meshes(folder)
        unit_done("vehicles")
    if unit("grass_sky"):
        ensure_import(os.path.join(RAW, "Instances", "grass_patches.glb"), "/Game/World/Grass/Import", "static")
        ensure_import(os.path.join(RAW, "Sky", "environment_sky.exr"), "/Game/World/Sky/Lighting", "sky")
        ensure_import(os.path.join(RAW, "Sky", "environment_sky_visible.exr"), "/Game/World/Sky/Visible", "sky")
        # one material instance per blade family: its four source blade colours and its blades' height
        patches = mesh_map("/Game/World/Grass/Import")
        MEL = unreal.MaterialEditingLibrary
        for fam in load_manifest("lawns_manifest.json").get("families", []):
            mi = LIB.make_instance_from(None, M["grass"], "/Game/World/Grass/MI_Grass_%s" % fam["name"])
            MEL.set_material_instance_scalar_parameter_value(mi, "TuftHeight", max(0.5, fam["height_cm"]["p90"]))
            cols = (fam["colors"] + fam["colors"][-1:] * 4)[:4]
            for slot, c in zip(("ColorLush", "ColorMeadow", "ColorOlive", "ColorStraw"), cols):
                MEL.set_material_instance_vector_parameter_value(mi, slot, unreal.LinearColor(c[0], c[1], c[2], 1.0))
            MEL.update_material_instance(mi)
            for n in fam["patches"] + fam["edge_patches"]:
                sm = patches.get(strip_prefix(n))
                if sm is None:
                    error("grass patch %s was not imported (have %s)" % (n, sorted(patches)[:6]))
                    continue
                sm.set_material(0, mi)
                # the far versions (exporter GRASS_LODS) as LOD 1, 2 from their distances: screen size ~ the patch's
                # bounding radius over the distance (90 deg view)
                sizes, lods = [1.0], []
                for lod in fam.get("lods", []):
                    src = patches.get(strip_prefix(n) + lod["suffix"])
                    if src is None:
                        error("grass patch LOD %s%s was not imported" % (n, lod["suffix"]))
                        break
                    lods.append(src)
                    half = 0.5 * (fam["edge_m"] if "Edge" in n else fam["patch_m"])
                    sizes.append(max(1e-4, half * 1.4142 / lod["from_m"]))
                if lods and LIB.set_mesh_lods(sm, lods, sizes) != len(lods) + 1:
                    error("grass patch %s: LODs were not set" % n)
        patches = sm = None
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
        vis = lit = mi = sky_mi = None
        unit_done("grass_sky")
    # ---- what the units found
    check_meshes("house", [e["mesh"] for e in layout["hero_static"]], mesh_names(HERO_FOLDERS.values()), HERO_FOLDERS.values())
    worst = acc.get("hero_worst", 0.0)
    REPORT["alignment"]["hero_worst_err_uu"] = worst
    log("hero alignment worst error %.3f UU" % worst)
    if worst >= 0.5:
        warn("hero alignment error %.3f UU exceeds 0.5 UU" % worst)
    prop_folders = ["/Game/World/Props/%s" % z for z in PROP_ZONES]
    check_meshes("prop", [p["mesh"] for p in props], mesh_names(prop_folders), prop_folders)
    REPORT["alignment"]["props_worst_center_err_uu"] = acc.get("props_worst", 0.0)
    chunk_folders = ["/Game/World/NeighborhoodInstances/Chunks/%02d" % i for i in range(nb_chunk_files())]
    check_meshes("neighbourhood", [c["mesh"] for c in inst["nb_chunks"]], mesh_names(chunk_folders), chunk_folders)
    REPORT["alignment"]["chunks_worst_err_uu"] = acc.get("chunks_worst", 0.0)
    doors = load_manifest("doors_manifest.json")["doors"]
    door_names = sorted({n for d in doors for n in (d["mesh"], d.get("glass_mesh")) if n})
    check_meshes("door", door_names, mesh_names(DOOR_FOLDERS), DOOR_FOLDERS)
    save_all()
    mem("world done")


# ------------------------------------------------------------------------------------------------
# Step: collision
# ------------------------------------------------------------------------------------------------
# Material-slot keywords of thin decorative parts (trailing pothos vines, leaves) that must not become prop hulls:
# a hull around vines hanging over a shelf edge wraps the shelf board and wedges the prop in place.
FOLIAGE_KEYWORDS = ["Stem", "Leaf", "Leaves", "Vine", "Foliage", "Frond", "Petal"]


def build_collision():
    """A mesh folder per unit (see "passes" above)."""
    acc = STATE["acc"]
    mem("collision start")
    cas_roots = list(HERO_FOLDERS.values()) + DOOR_FOLDERS + ["/Game/World/NeighborhoodInstances"]
    for folder in [f for root in cas_roots for f in mesh_folders(root)]:
        u = "collision:" + folder
        if not unit(u):
            continue
        for sm in assets_in(folder, unreal.StaticMesh):
            info = LIB.set_complex_as_simple(sm, True)
            n = acc.get("n_cas", 0)
            if n < 3 or "has_tri=0" in info:
                log("complex collision", sm.get_name(), info)
            if "has_tri=0" in info:
                warn("no triangle collision for %s (%s)" % (sm.get_name(), info))
            acc["n_cas"] = n + 1
        sm = None
        release_meshes(folder, "collision " + folder)
        unit_done(u)
    props = {p["mesh"]: p for p in load_manifest("props_manifest.json")["props"]}
    for zone in PROP_ZONES:
        u, folder = "collision:props:" + zone, "/Game/World/Props/%s" % zone
        if not unit(u):
            continue
        for name, sm in mesh_map(folder).items():
            p = props.get(name)
            small = p is not None and max(p["size_cm"]) < 6.0
            info = LIB.set_simple_collision(sm, not small, 4, FOLIAGE_KEYWORDS)
            n = acc.get("n_cvx", 0)
            if n < 3 or "excluded_sections=0" not in info:
                log("prop collision", name, info)
            acc["n_cvx"] = n + 1
        sm = None
        release_meshes(folder, "collision props " + zone)
        unit_done(u)
    if unit("collision:grass"):
        for sm in assets_in("/Game/World/Grass", unreal.StaticMesh):
            LIB.set_simple_collision(sm, False, 1, [])
            bs = sm.get_editor_property("body_setup")
            if bs:
                set_enum(bs, "collision_trace_flag", "DEFAULT")
        sm = bs = None
        unit_done("collision:grass")
    REPORT["counts"]["complex_as_simple_meshes"] = acc.get("n_cas", 0)
    REPORT["counts"]["convex_prop_meshes"] = acc.get("n_cvx", 0)
    log("collision: %d ComplexAsSimple, %d prop convex/box" % (acc.get("n_cas", 0), acc.get("n_cvx", 0)))
    save_all()
    mem("collision done")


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
    door_meshes = {}
    for folder in DOOR_FOLDERS:
        door_meshes.update(mesh_map(folder))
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
    setp(g, "cat_world_mpc", M["mpc"])
    # the blade families (lawns_manifest.json): patch meshes, their material instance and the lawn surfaces' materials
    patches = mesh_map("/Game/World/Grass/Import")
    fams = []
    for fam in load_manifest("lawns_manifest.json").get("families", []):
        f = unreal.LawnGrassFamily()
        f.set_editor_property("name", fam["name"])
        f.set_editor_property("patches", [patches[strip_prefix(n)] for n in fam["patches"] if strip_prefix(n) in patches])
        f.set_editor_property("edge_patches", [patches[strip_prefix(n)] for n in fam["edge_patches"] if strip_prefix(n) in patches])
        f.set_editor_property("material", mi_by_path("/Game/World/Grass/MI_Grass_%s" % fam["name"]))
        f.set_editor_property("patch_size", 100.0 * fam["patch_m"])
        surfs = []
        for sname in fam["surfaces"]:
            name, desc = material_desc(sname)
            smi = blender_material(name, desc, M)[0] if desc is not None else None
            if smi is None:
                warn("grass family %s: lawn surface material %s has no material instance; its lawns get no grass" % (fam["name"], sname))
            else:
                surfs.append(smi)
        f.set_editor_property("surfaces", surfs)
        fams.append(f)
        log("grass family %s: %d + %d patches, %d blades/m2, blades p50 %.1f cm, on %s" % (
            fam["name"], len(fam["patches"]), len(fam["edge_patches"]), fam["blades_per_m2"], fam["height_cm"]["p50"],
            ", ".join(fam["surfaces"])))
    setp(g, "families", fams)
    patches = None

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

    # ---- grass: tiled against the placed level now and saved with the map (the game would trace it at start).
    # Within the navigation bounds + 100 m: the lawn material also covers the whole neighbourhood grade and the
    # greenbelts, and patches are drawn only within 60 m of the camera.
    setp(g, "region_center", v3(c))
    setp(g, "region_extent", v3([ext[0] + 10000.0, ext[1] + 10000.0, 100000.0]))
    t_g = time.time()
    g.regenerate()
    log("grass: %d patches tiled (%.0f s)" % (g.get_num_instances(), time.time() - t_g))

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


def write_report(t0):
    REPORT["seconds"] = round(STATE["seconds"] + time.time() - t0, 1)
    REPORT["memory"]["passes"] = max(PASS, 1)
    with open(os.path.join(LOG_DIR, "ue_build_report.json"), "w", encoding="utf-8") as f:
        json.dump(REPORT, f, indent=1)
    if os.path.isfile(STATE_FILE):
        os.remove(STATE_FILE)


def main():
    global BUDGET_GB
    t0 = time.time()
    os.makedirs(LOG_DIR, exist_ok=True)
    if PASS > 1:
        load_state()
    else:
        stage_manifests()
    BUDGET_GB = pass_budget_gb()
    if BUDGET_GB is not None:
        log("pass %d: memory budget %.1f GB" % (PASS, BUDGET_GB))
    try:
        if "materials" in STEPS and unit("materials"):
            M = build_masters()
            unit_done("materials")
        else:
            M = load_masters()
        if "cats" in STEPS and unit("cats"):
            build_cats(M)
            unit_done("cats")
        if "world" in STEPS:
            build_world(M)
            write_material_reports()
            if REPORT["errors"]:
                # a map without the house would load as sky, cats and glass; stop before it is saved
                write_report(t0)
                log("FAILED with %d errors (the map was not saved) -> tools/logs/ue_build_report.json" % len(REPORT["errors"]))
                return
        if "collision" in STEPS:
            build_collision()
        if "level" in STEPS and unit("level", LEVEL_NEED_GB):
            build_level(M)
            mem("level done")
            unit_done("level")
    except NextPass as e:
        save_all()
        STATE["seconds"] += time.time() - t0
        save_state()
        mem("end of pass %d" % PASS)
        log("CONTINUE in pass %d (%s)" % (PASS + 1, e))
        return
    write_report(t0)
    log("DONE in %.1fs, %d warnings -> tools/logs/ue_build_report.json" % (REPORT["seconds"], len(REPORT["warnings"])))


main()
