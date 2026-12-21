"""
Cat Simulator graphics audit - Cycles ground truth.

    blender -b Models/House/house_replica.blend --python tools/graphics_audit/render_cycles_reference.py -- \
        [--shots all|Cam_01,Cats_]  [--spp 0 (=scene setting)]  [--skip-existing 1]  [--scenes-only 1]  [--lut-only 1]
        [--light all|sun|sky  --out Reference_sun]   lighting decomposition: sun only (world lighting strength 0)
                                                     or sky only (sun lamps 0), written to another folder

The source .blend is opened read-only: saving is blocked by a save_pre handler, every change below
(camera exposure, night lights hidden, imported cats, temporary cameras) lives only in memory.

Outputs (UnrealCatSim/GraphicsAudit/):
    scenes.json                  every audit shot: the 25 authored cameras + three-cat showcase shots
                                 (camera, exposure, cat placements in UE coordinates) - read by the game
    Reference/<shot>.png         display-referred Cycles render (scene view transform + look + camera EV)
    Reference/<shot>.exr         scene-linear Cycles render (camera EV applied), for exposure diagnostics
    Reference/references.json    render settings and timings
    ViewTransform/view_lut.png   the scene's view transform (AgX + look) baked into a 64^3 LUT strip,
                                 indexed by log2(x/0.18) in [LUT_MIN_EV, LUT_MAX_EV] - the game tonemapper
"""
import bpy
import json
import math
import os
import sys
import time
from mathutils import Matrix, Vector

SRC_BLEND = bpy.data.filepath


@bpy.app.handlers.persistent
def _forbid_save(*_args):
    raise RuntimeError("render_cycles_reference.py: saving is forbidden (source assets are read-only)")


bpy.app.handlers.save_pre.append(_forbid_save)

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, "..", ".."))
AUDIT = os.path.join(REPO, "UnrealCatSim", "GraphicsAudit")
REF_DIR = os.path.join(AUDIT, "Reference")  # replaced by --out after OPT is parsed
LUT_DIR = os.path.join(AUDIT, "ViewTransform")
CATS_SRC = os.path.join(REPO, "Models", "Cats")
T0 = time.time()



def log(*a):
    print("[cycles-ref %7.1fs]" % (time.time() - T0), *a, flush=True)


def parse_args():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    o = dict(shots="all", spp=0, skip_existing=0, scenes_only=0, lut_only=0, light="all", out="Reference")
    i = 0
    while i < len(argv):
        k = argv[i].lstrip("-").replace("-", "_")
        v = argv[i + 1] if i + 1 < len(argv) else ""
        o[k] = int(v) if k in ("spp", "skip_existing", "scenes_only", "lut_only") else v
        i += 2
    return o


OPT = parse_args()
REF_DIR = os.path.join(AUDIT, OPT["out"])
SC = bpy.context.scene
VL = bpy.context.view_layer


def b2ue_pos(v):
    return [round(100.0 * v[0], 3), round(-100.0 * v[1], 3), round(100.0 * v[2], 3)]


def b2ue_dir(v):
    return [round(v[0], 6), round(-v[1], 6), round(v[2], 6)]


def bake_view_lut():
    sys.path.insert(0, HERE)
    import view_lut
    path, meta = view_lut.bake(SC, LUT_DIR)
    log("view LUT baked:", meta["view_transform"], "/", meta["look"], "->", path)


# ----------------------------------------------------------------------------------------------
# Scene / placement helpers
# ----------------------------------------------------------------------------------------------
def depsgraph():
    VL.update()
    return bpy.context.evaluated_depsgraph_get()


def ray(dg, origin, direction, dist):
    d = Vector(direction).normalized()
    hit, loc, nrm, _idx, ob, _m = SC.ray_cast(dg, Vector(origin), d, distance=dist)
    return (loc, nrm, ob) if hit else None


def camera_record(cam_ob, name=None, base=None):
    m = cam_ob.matrix_world
    fwd = (m.to_3x3() @ Vector((0, 0, -1))).normalized()
    up = (m.to_3x3() @ Vector((0, 1, 0))).normalized()
    cd = cam_ob.data
    W, H = SC.render.resolution_x, SC.render.resolution_y
    fit = cd.sensor_fit if cd.sensor_fit != "AUTO" else ("HORIZONTAL" if W >= H else "VERTICAL")
    if fit == "HORIZONTAL":
        hfov = 2.0 * math.atan(cd.sensor_width * 0.5 / cd.lens)
    else:
        vfov = 2.0 * math.atan(cd.sensor_height * 0.5 / cd.lens)
        hfov = 2.0 * math.atan(math.tan(vfov * 0.5) * W / H)
    rec = dict(name=name or cam_ob.name, kind="camera", pos_b=[round(x, 4) for x in m.translation],
               pos_ue=b2ue_pos(m.translation), forward_ue=b2ue_dir(fwd), up_ue=b2ue_dir(up),
               lens_mm=round(cd.lens, 3), hfov_deg=round(math.degrees(hfov), 4),
               ev_exposure=float(cam_ob.get("ev_exposure", (base or {}).get("ev_exposure", 0.0))),
               env_mode=str(cam_ob.get("env_mode", (base or {}).get("env_mode", ""))), aspect=[W, H], cats=[])
    if abs(cd.shift_x) > 1e-4 or abs(cd.shift_y) > 1e-4:
        rec["lens_shift"] = [cd.shift_x, cd.shift_y]
        log("WARNING camera %s uses lens shift %s (not reproduced in UE)" % (cam_ob.name, rec["lens_shift"]))
    if cd.dof.use_dof:
        rec["dof_disabled"] = True
    return rec


# Showcase rooms: base authored camera -> the cats are placed on the floor in front of it and shot by a
# low, close camera. Poses rotate across rooms so every cat is seen standing, sitting and loafing.
CAT_ROOMS = [
    ("Cats_01_Kitchen", ("Cam_07_",)),
    ("Cats_02_FamilyRoom", ("Cam_21_",)),
    ("Cats_03_Upstairs", ("Cam_13_", "Cam_15_", "Cam_16_", "Cam_12_")),
    ("Cats_04_Foyer", ("Cam_17_",)),
    ("Cats_05_PoolDeck", ("Cam_04_",)),
    ("Cats_06_FrontWalk", ("Cam_01_",)),
]
CATS = ["cheezit", "oreo", "tokoyami"]
POSES = ["Idle_Stand", "Idle_Sit", "Idle_Loaf"]
YAW_OFFSETS = [52.0, 12.0, -48.0]   # relative to facing the camera, left -> right
SPACING = 0.46                      # m between cat centres
CAM_BACK = 1.62                     # m behind the group centre
CAM_HEIGHT = 0.40                   # m above the floor
CAT_LENS = 30.0


def spot_ok(dg, p, floor_z):
    h = ray(dg, (p.x, p.y, floor_z + 0.6), (0, 0, -1), 0.9)
    if not h or abs(h[0].z - floor_z) > 0.035 or h[1].z < 0.96:
        return None
    base = Vector((p.x, p.y, h[0].z))
    if ray(dg, base + Vector((0, 0, 0.02)), (0, 0, 1), 0.5):
        return None
    for k in range(8):
        a = k * math.pi / 4.0
        for z in (0.06, 0.2):
            if ray(dg, base + Vector((0, 0, z)), (math.cos(a), math.sin(a), 0.0), 0.3):
                return None
    return base


def frustum_blocked(dg, cam, target, near=0.85):
    """True if anything but floor lies within `near` m across a 9x7 grid of the shot's view rays."""
    look = (target - cam).normalized()
    right = look.cross(Vector((0, 0, 1))).normalized()
    up = right.cross(look).normalized()
    th = math.tan(math.atan(18.0 / CAT_LENS))
    tv = th * 0.75
    for ix in range(9):
        for iy in range(7):
            dv = look + right * (th * (ix / 4.0 - 1.0)) + up * (tv * (iy / 3.0 - 1.0))
            h = ray(dg, cam, dv, near)
            if h and h[1].z < 0.9:
                return True
    return False


def solve_cat_room(dg, name, base_cam):
    m = base_cam.matrix_world
    f3 = m.to_3x3() @ Vector((0, 0, -1))
    f = Vector((f3.x, f3.y, 0.0)).normalized()
    r = Vector((f.y, -f.x, 0.0))
    c0 = m.translation
    best = None
    why = {}

    def rej(k):
        why[k] = why.get(k, 0) + 1
    lats = [0.0] + [sgn * 0.25 * k for k in range(1, 8) for sgn in (-1, 1)]
    for d in [1.0 + 0.2 * i for i in range(17)]:
        for lat in lats:
            centre = c0 + f * d + r * lat
            h = ray(dg, (centre.x, centre.y, c0.z), (0, 0, -1), c0.z + 3.0)
            if not h or h[1].z < 0.96 or not (0.9 <= c0.z - h[0].z <= 2.2):
                rej("centre_floor")
                continue
            fz = h[0].z
            spots = []
            for i, k in enumerate((-1, 0, 1)):
                p = centre + r * (k * SPACING) + f * (0.12 if k == 0 else 0.0)
                s = spot_ok(dg, p, fz)
                if s is None:
                    break
                spots.append(s)
            if len(spots) != 3:
                rej("spot_%d" % len(spots))
                continue
            cam = Vector((centre.x, centre.y, fz)) - f * CAM_BACK + Vector((0, 0, CAM_HEIGHT))
            if any(ray(dg, cam, dv, 0.25) for dv in ((1, 0, 0), (-1, 0, 0), (0, 1, 0), (0, -1, 0), (0, 0, 1), (0, 0, -1))):
                rej("camera_clearance")
                continue
            seen = True
            for s in spots:
                for z in (0.05, 0.22):
                    tgt = s + Vector((0, 0, z))
                    dv = tgt - cam
                    hit = ray(dg, cam, dv, dv.length)
                    if hit and (hit[0] - cam).length < dv.length - 0.12:
                        seen = False
            if not seen:
                rej("cats_not_visible")
                continue
            if frustum_blocked(dg, cam, Vector((centre.x, centre.y, fz + 0.13))):
                rej("frustum_blocked")
                continue
            best = (centre, fz, spots, cam, d, lat)
            break
        if best:
            break
    if not best:
        log("WARNING no valid cat placement for", name, "from", base_cam.name, why)
        return None
    centre, fz, spots, cam, d, lat = best
    target = Vector((centre.x, centre.y, fz + 0.13))
    look = (target - cam).normalized()
    rot = look.to_track_quat("-Z", "Y").to_matrix().to_4x4()
    cam_data = bpy.data.cameras.new("__audit_" + name)
    cam_data.lens = CAT_LENS
    cam_data.sensor_width = 36.0
    cam_data.sensor_fit = "HORIZONTAL"
    cam_data.clip_start = 0.05
    cam_ob = bpy.data.objects.new("__audit_" + name, cam_data)
    SC.collection.objects.link(cam_ob)
    cam_ob.matrix_world = Matrix.Translation(cam) @ rot
    rec = camera_record(cam_ob, name, dict(ev_exposure=base_cam.get("ev_exposure", 0.0), env_mode=base_cam.get("env_mode", "")))
    rec["kind"] = "cats"
    rec["base_camera"] = base_cam.name
    rec["placement"] = dict(distance_m=round(d, 2), lateral_m=lat, floor_z_b=round(fz, 4))
    k = CAT_ROOMS.index(next(x for x in CAT_ROOMS if x[0] == name))
    for i, s in enumerate(spots):
        to_cam = cam - s
        yaw_b = math.degrees(math.atan2(to_cam.y, to_cam.x)) + YAW_OFFSETS[i]
        rec["cats"].append(dict(cat=CATS[i], clip=POSES[(i + k) % 3], time=0.0, pos_b=[round(x, 4) for x in s],
                                pos_ue=b2ue_pos(s), yaw_b=round(yaw_b, 3), yaw_ue=round(-yaw_b, 3)))
    log("cat room", name, "base", base_cam.name, "d=%.1f lat=%.1f floor=%.3f" % (d, lat, fz))
    return rec, cam_ob


# ----------------------------------------------------------------------------------------------
# Cats in Blender (imported in memory from the read-only GLBs)
# ----------------------------------------------------------------------------------------------
def import_cat(cat):
    before_o, before_a = set(bpy.data.objects), set(bpy.data.actions)
    bpy.ops.import_scene.gltf(filepath=os.path.join(CATS_SRC, cat + ".glb"))
    objs = [o for o in bpy.data.objects if o not in before_o]
    acts = [a for a in bpy.data.actions if a not in before_a]
    arm = next(o for o in objs if o.type == "ARMATURE")
    root = arm
    while root.parent is not None:
        root = root.parent
    log("imported", cat, "objects", len(objs), "actions", len(acts), "root", root.name)
    return dict(objs=objs, acts=acts, arm=arm, root=root, rest=root.matrix_world.copy())


def cat_forward_b(c):
    arm = c["arm"]
    bones = arm.data.bones
    head = next((bones[n] for n in ("Head", "head") if n in bones), None)
    pelvis = next((bones[n] for n in ("Pelvis", "pelvis", "Hips") if n in bones), None)
    if head is None or pelvis is None:
        return 0.0
    d = arm.matrix_world @ head.head_local - arm.matrix_world @ pelvis.head_local
    return math.atan2(d.y, d.x)


def pose_cat(c, clip):
    arm = c["arm"]
    act = next((a for a in c["acts"] if a.name == clip), None) or \
        next((a for a in c["acts"] if clip.lower() in a.name.lower()), None)
    ad = arm.animation_data_create()
    for tr in list(ad.nla_tracks):
        ad.nla_tracks.remove(tr)
    ad.action = None
    if act is None:
        log("WARNING no action", clip, "for", arm.name, [a.name for a in c["acts"]][:6])
        return
    tr = ad.nla_tracks.new()
    st = tr.strips.new(act.name, int(SC.frame_current), act)
    st.extrapolation = "HOLD"
    if hasattr(st, "action_slot") and getattr(act, "slots", None) and len(act.slots):
        try:
            st.action_slot = act.slots[0]
        except Exception:  # noqa: BLE001
            pass


def show_cats(cats, placements):
    by = {p["cat"]: p for p in placements}
    for name, c in cats.items():
        p = by.get(name)
        for o in c["objs"]:
            o.hide_render = p is None
            o.hide_viewport = p is None
        if p is None:
            continue
        delta = math.radians(p["yaw_b"]) - c["fwd0"]
        c["root"].matrix_world = Matrix.Translation(Vector(p["pos_b"])) @ Matrix.Rotation(delta, 4, "Z") @ \
            Matrix.Translation(-c["rest"].translation) @ c["rest"]
        pose_cat(c, p["clip"])


# ----------------------------------------------------------------------------------------------
# Rendering
# ----------------------------------------------------------------------------------------------
def setup_render():
    SC.render.engine = "CYCLES"
    prefs = bpy.context.preferences.addons["cycles"].preferences
    device = "CPU"
    for dt in ("OPTIX", "CUDA"):
        try:
            prefs.compute_device_type = dt
            prefs.get_devices()
            gpus = [d for d in prefs.devices if d.type != "CPU"]
            if not gpus:
                continue
            for d in prefs.devices:
                d.use = d.type != "CPU"
            SC.cycles.device = "GPU"
            device = dt
            break
        except TypeError:
            continue
    if OPT["spp"] > 0:
        SC.cycles.samples = OPT["spp"]
    SC.render.resolution_percentage = 100
    SC.render.use_motion_blur = False
    col = bpy.data.collections.get("10b_Electrical_Lights_NightOptional")
    if col is not None:
        col.hide_render = True
    for o in SC.objects:
        if o.type == "LIGHT" and o.name.startswith("NightOpt"):
            o.hide_render = True
    for o in SC.objects:
        if o.type == "CAMERA":
            o.data.dof.use_dof = False
    return device


def render_shot(rec, cam_ob):
    png = os.path.join(REF_DIR, rec["name"] + ".png")
    exr = os.path.join(REF_DIR, rec["name"] + ".exr")
    if OPT["skip_existing"] and os.path.exists(png):
        log("skip", rec["name"])
        return None
    SC.camera = cam_ob
    SC.view_settings.exposure = rec["ev_exposure"]
    t = time.time()
    bpy.ops.render.render(write_still=False)
    res = bpy.data.images["Render Result"]
    st = SC.render.image_settings
    st.file_format, st.color_mode, st.color_depth = "PNG", "RGB", "8"
    res.save_render(png, scene=SC)
    st.file_format, st.color_mode, st.color_depth = "OPEN_EXR", "RGB", "16"
    res.save_render(exr, scene=SC)
    dt = time.time() - t
    log("rendered %-34s %6.1fs  EV %+.2f" % (rec["name"], dt, rec["ev_exposure"]))
    return round(dt, 1)


def apply_light_filter():
    """--light sun: the world's lighting background (the non-camera branch of the Light Path mix) at strength 0;
    --light sky: every sun lamp at 0. In memory only."""
    if OPT["light"] == "all":
        return
    if OPT["light"] == "sky":
        for o in SC.objects:
            if o.type == "LIGHT" and o.data.type == "SUN":
                o.data.energy = 0.0
                log("sky only: sun", o.name, "off")
    elif OPT["light"] == "sun":
        nt = SC.world.node_tree
        for n in nt.nodes:
            if n.bl_idname != "ShaderNodeMixShader" or not n.inputs[0].is_linked:
                continue
            if n.inputs[0].links[0].from_node.bl_idname != "ShaderNodeLightPath":
                continue
            # factor = Is Camera Ray: input 1 is what every non-camera ray sees (the lighting sky)
            for l in n.inputs[1].links:
                if l.from_node.bl_idname == "ShaderNodeBackground":
                    l.from_node.inputs["Strength"].default_value = 0.0
                    log("sun only: world lighting background", l.from_node.name, "off")
    for o in SC.objects:
        if o.type == "LIGHT" and not o.hide_render and o.data.type != "SUN":
            log("note: other light still on:", o.name, o.data.type, o.data.energy)


def main():
    os.makedirs(REF_DIR, exist_ok=True)
    log("source:", SRC_BLEND, "view:", SC.view_settings.view_transform, "/", SC.view_settings.look)
    bake_view_lut()
    if OPT["lut_only"]:
        return
    cams = sorted((o for o in SC.objects if o.type == "CAMERA"), key=lambda o: o.name)
    shots = [(camera_record(c), c) for c in cams]
    dg = depsgraph()
    for name, prefixes in CAT_ROOMS:
        for prefix in prefixes:
            base = next((c for c in cams if c.name.startswith(prefix)), None)
            r = solve_cat_room(dg, name, base) if base is not None else None
            if r:
                shots.append(r)
                break
    scenes = dict(source=os.path.relpath(SRC_BLEND, REPO).replace("\\", "/"), resolution=[SC.render.resolution_x, SC.render.resolution_y],
                  view_transform=SC.view_settings.view_transform, look=SC.view_settings.look,
                  frame=SC.frame_current, shots=[s for s, _ in shots])
    if OPT["out"] == "Reference":
        with open(os.path.join(AUDIT, "scenes.json"), "w") as f:
            json.dump(scenes, f, indent=1)
    log("scenes.json: %d shots (%d cat showcases)" % (len(shots), sum(1 for s, _ in shots if s["kind"] == "cats")))
    if OPT["scenes_only"]:
        return
    device = setup_render()
    apply_light_filter()
    cats = {}
    if any(s["kind"] == "cats" for s, _ in shots):
        for c in CATS:
            cats[c] = import_cat(c)
            cats[c]["fwd0"] = cat_forward_b(cats[c])
    wanted = None if OPT["shots"] == "all" else [p.strip() for p in OPT["shots"].split(",") if p.strip()]
    done = []
    for rec, cam_ob in shots:
        if wanted and not any(rec["name"].startswith(p) for p in wanted):
            continue
        show_cats(cats, rec["cats"])
        secs = render_shot(rec, cam_ob)
        done.append(dict(shot=rec["name"], seconds=secs, exposure=rec["ev_exposure"]))
    with open(os.path.join(REF_DIR, "references.json"), "w") as f:
        json.dump(dict(device=device, samples=SC.cycles.samples, adaptive_threshold=SC.cycles.adaptive_threshold,
                       denoiser=SC.cycles.denoiser if SC.cycles.use_denoising else None,
                       max_bounces=SC.cycles.max_bounces, view_transform=SC.view_settings.view_transform,
                       look=SC.view_settings.look, renders=done), f, indent=1)
    log("done. source blend untouched:", SRC_BLEND)


main()
