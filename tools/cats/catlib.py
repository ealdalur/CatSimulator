"""Shared helpers for the cat improvement pipeline (runs inside Blender).

Never writes to ./Models/Cats/: the source GLBs are only imported."""
import bpy
import numpy as np

FPS = 30  # the source clips are keyed at 30 fps; importing at Blender's default 24 resamples them

LOOP_CLIPS = {"Idle_Stand", "Idle_Sit", "Idle_Loaf", "Walk", "Trot", "Gallop_Run", "Crouch_Idle", "Crouch_Stalk",
              "Jump_Apex_Glide", "Cuddle_Curl_Together", "Fight_Arch_Hiss", "Fight_Swipe_Combo_LR",
              "Dance_01_Bipedal_Groove", "Dance_02_Catwalk_Shuffle", "Dance_03_Headspin_Breakdance"}

HEAD = ["Head", "Jaw", "Ear_L", "Ear_R"]
EARS = ["Ear_L", "Ear_R"]
TAIL = ["Tail_01", "Tail_02", "Tail_03", "Tail_04", "Tail_05"]
FORE = ["UpperArm_L", "Forearm_L", "Paw_L", "UpperArm_R", "Forearm_R", "Paw_R"]
HIND = ["Thigh_L", "Shin_L", "Hock_L", "HindPaw_L", "Thigh_R", "Shin_R", "Hock_R", "HindPaw_R"]
PAWS = ["Paw_L", "Paw_R", "HindPaw_L", "HindPaw_R"]


def load_cat(glb):
    """Import a cat GLB into an empty scene at 30 fps; drop the stray helper sphere. Returns (armature, mesh)."""
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.context.scene.render.fps = FPS
    bpy.ops.import_scene.gltf(filepath=glb, bone_heuristic="BLENDER")
    for o in list(bpy.data.objects):
        if o.type == "MESH" and not o.name.startswith("CatMesh"):
            me = o.data
            bpy.data.objects.remove(o)
            if me.users == 0:
                bpy.data.meshes.remove(me)
    arm = next(o for o in bpy.data.objects if o.type == "ARMATURE")
    mesh = next(o for o in bpy.data.objects if o.type == "MESH")
    return arm, mesh


def export_cat(path):
    bpy.ops.export_scene.gltf(filepath=path, export_format="GLB", export_animation_mode="ACTIONS", export_yup=True,
                              export_tangents=True, export_image_format="AUTO", export_extras=True)


def vertex_weights(mesh):
    """(N, groups) weight matrix and the group names."""
    names = [g.name for g in mesh.vertex_groups]
    W = np.zeros((len(mesh.data.vertices), len(names)), dtype=np.float32)
    for v in mesh.data.vertices:
        for g in v.groups:
            W[v.index, g.group] = g.weight
    s = W.sum(1, keepdims=True)
    s[s == 0] = 1
    return W / s, names


def wsum(W, names, bones):
    idx = [names.index(b) for b in bones if b in names]
    return W[:, idx].sum(1) if idx else np.zeros(len(W), np.float32)


def material_vertex_mask(mesh, mat_index):
    m = np.zeros(len(mesh.data.vertices), bool)
    for p in mesh.data.polygons:
        if p.material_index == mat_index:
            m[list(p.vertices)] = True
    return m


def get_co(mesh):
    c = np.empty(len(mesh.data.vertices) * 3, np.float32)
    mesh.data.vertices.foreach_get("co", c)
    return c.reshape(-1, 3)


def set_co(mesh, co):
    mesh.data.vertices.foreach_set("co", co.astype(np.float32).ravel())
    mesh.data.update()


def smoothstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3 - 2 * t)


def vnoise(P, freq, seed=0):
    """Smooth 3D value noise in [0,1] for points P (N,3)."""
    p = P * freq
    i = np.floor(p).astype(np.int64)
    f = p - i
    u = f * f * (3 - 2 * f)

    def h(ix, iy, iz):
        n = ix * 374761393 + iy * 668265263 + iz * 2147483647 + seed * 144665
        n = (n ^ (n >> 13)) * 1274126177
        n = n ^ (n >> 16)
        return (n & 0xFFFF).astype(np.float32) / 65535.0

    out = 0
    for dx in (0, 1):
        for dy in (0, 1):
            for dz in (0, 1):
                w = (u[:, 0] if dx else 1 - u[:, 0]) * (u[:, 1] if dy else 1 - u[:, 1]) * (u[:, 2] if dz else 1 - u[:, 2])
                out = out + w * h(i[:, 0] + dx, i[:, 1] + dy, i[:, 2] + dz)
    return out


def fbm(P, freq, octaves=3, seed=0):
    tot, amp, norm = 0, 1.0, 0
    for o in range(octaves):
        tot = tot + amp * vnoise(P, freq * (2 ** o), seed + o * 17)
        norm += amp
        amp *= 0.5
    return tot / norm


def srgb_to_lin(c):
    c = np.asarray(c, np.float32)
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def lin_to_srgb(c):
    c = np.clip(c, 0, None)
    return np.where(c <= 0.0031308, c * 12.92, 1.055 * np.power(c, 1 / 2.4) - 0.055)


def rgb255(r, g, b):
    return srgb_to_lin(np.array([r, g, b], np.float32) / 255.0)


def box_blur(img, r):
    """Separable box blur of an (H, W[, C]) array with radius r (edge-clamped)."""
    def blur1(a, axis):
        a = np.moveaxis(a, axis, 0)
        pad = np.concatenate([np.repeat(a[:1], r + 1, 0), a, np.repeat(a[-1:], r, 0)], 0)
        cs = np.cumsum(pad, 0, dtype=np.float64)
        out = (cs[2 * r + 1:] - cs[:-2 * r - 1]) / (2 * r + 1)
        return np.moveaxis(out.astype(np.float32), 0, axis)
    return blur1(blur1(img, 0), 1)


def masked_blur(img, valid, r, passes=2):
    """Blur that ignores texels outside the UV islands (so the padding colour does not bleed in)."""
    v = valid.astype(np.float32)
    a = img * (v[..., None] if img.ndim == 3 else v)
    for _ in range(passes):
        a = box_blur(a, r)
        v = box_blur(v, r)
    vv = np.maximum(v, 1e-4)
    return a / (vv[..., None] if img.ndim == 3 else vv)


def dilate_fill(img, filled, todo, iters=24):
    """Grow `img` from `filled` texels into the `todo` texels (UV-island padding), one ring per iteration."""
    img = img.copy()
    have = filled.copy()
    for _ in range(iters):
        need = todo & ~have
        if not need.any():
            break
        acc = np.zeros_like(img)
        cnt = np.zeros(have.shape, np.float32)
        for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1), (1, 1), (1, -1), (-1, 1), (-1, -1)):
            h = np.roll(have, (dy, dx), (0, 1))
            acc += np.roll(img, (dy, dx), (0, 1)) * h[..., None]
            cnt += h
        grow = need & (cnt > 0)
        img[grow] = acc[grow] / cnt[grow][:, None]
        have |= grow
    return img


def image_array(img):
    w, h = img.size
    a = np.empty(w * h * 4, np.float32)
    img.pixels.foreach_get(a)
    return a.reshape(h, w, 4)


def set_image_array(img, arr):
    img.pixels.foreach_set(np.ascontiguousarray(arr, np.float32).ravel())
    img.update()
    img.pack()


def bake_vertex_fields(mesh, fields, size, mat_index=0, margin=16):
    """Bake per-vertex float fields into UV space of the faces using `mat_index`.

    fields: dict name -> (N,3) array.  Values are written through an emission shader into 32-bit float images.
    Returns dict name -> (size, size, 3) array plus 'valid' (size, size) bool (texels covered, incl. margin)."""
    sc = bpy.context.scene
    sc.render.engine = "CYCLES"
    sc.cycles.samples = 1
    sc.cycles.use_denoising = False
    try:
        prefs = bpy.context.preferences.addons["cycles"].preferences
        prefs.compute_device_type = "OPTIX"
        prefs.get_devices()
        for d in prefs.devices:
            d.use = True
        sc.cycles.device = "GPU"
    except Exception:
        pass
    # work on an unskinned copy so the source object and its materials stay untouched
    ob = mesh.copy()
    ob.data = mesh.data.copy()
    sc.collection.objects.link(ob)
    for m in list(ob.modifiers):
        ob.modifiers.remove(m)
    ob.parent = None
    ob.matrix_world = mesh.matrix_world.copy()
    me = ob.data
    lo, hi = {}, {}
    for name, val in fields.items():
        a = me.color_attributes.new("bk_" + name, "FLOAT_COLOR", "POINT")
        lo[name] = val.min(0)
        hi[name] = val.max(0)
        span = np.maximum(hi[name] - lo[name], 1e-6)
        rgba = np.ones((len(val), 4), np.float32)
        rgba[:, :3] = (val - lo[name]) / span
        a.data.foreach_set("color", rgba.ravel())
    dummy = bpy.data.images.new("bk_dummy", 8, 8, alpha=True, float_buffer=True)
    out = {}
    for name in list(fields) + ["valid", "core"]:
        img = bpy.data.images.new("bk_img_" + name, size, size, alpha=True, float_buffer=True)
        img.colorspace_settings.name = "Non-Color"
        img.pixels.foreach_set(np.zeros(size * size * 4, np.float32))
        mats = []
        for si in range(len(ob.material_slots)):
            m = bpy.data.materials.new("bk_mat_%s_%d" % (name, si))
            m.use_nodes = True
            nt = m.node_tree
            nt.nodes.clear()
            o = nt.nodes.new("ShaderNodeOutputMaterial")
            e = nt.nodes.new("ShaderNodeEmission")
            nt.links.new(e.outputs[0], o.inputs["Surface"])
            if name not in ("valid", "core"):
                at = nt.nodes.new("ShaderNodeAttribute")
                at.attribute_type = "GEOMETRY"
                at.attribute_name = "bk_" + name
                nt.links.new(at.outputs["Color"], e.inputs["Color"])
            else:
                e.inputs["Color"].default_value = (1, 1, 1, 1)
            t = nt.nodes.new("ShaderNodeTexImage")
            t.image = img if si == mat_index else dummy
            nt.nodes.active = t
            mats.append(m)
        for si, m in enumerate(mats):
            ob.material_slots[si].link = "OBJECT"
            ob.material_slots[si].material = m
        bpy.ops.object.select_all(action="DESELECT")
        ob.select_set(True)
        bpy.context.view_layer.objects.active = ob
        bpy.ops.object.bake(type="EMIT", margin=0 if name == "core" else margin, margin_type="EXTEND", use_clear=False)
        a = image_array(img)
        if name in ("valid", "core"):
            out[name] = a[..., 3] > 0.5
        else:
            out[name] = lo[name] + a[..., :3] * (hi[name] - lo[name])
        bpy.data.images.remove(img)
        for m in mats:
            bpy.data.materials.remove(m)
    bpy.data.images.remove(dummy)
    md = ob.data
    bpy.data.objects.remove(ob)
    bpy.data.meshes.remove(md)
    return out
