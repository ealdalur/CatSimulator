"""Improve the three cat GLBs (likeness, anatomy, animation) and write them to a separate folder.

    blender -b --python tools/cats/improve_cats.py -- <cat> <src.glb> <out.glb> [stages]

stages: comma list of tex,shape,anim (default all).  The source GLB is only imported, never written:
the originals in ./Models/Cats/ stay untouched (spec safety rule); outputs go to ./Models/Cats_v2/.

Everything is derived from the model's own data: the rest-pose vertex positions, the skin weights of the 31-bone
GeneralSkeleton and the face landmarks (eye-material centroids, nose tip) -- no hand-placed UV coordinates.
"""
import bpy
import os
import sys
import json
import math
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import catlib as L  # noqa: E402
import catanim as A  # noqa: E402

REPORT = {}


# ------------------------------------------------------------------------------------------------
# Rest-pose landmarks
# ------------------------------------------------------------------------------------------------
def landmarks(arm, mesh, W, names, co):
    eye = L.material_vertex_mask(mesh, 1)
    coat = L.material_vertex_mask(mesh, 0)
    lm = {}
    for s, nm in ((-1, "eye_L"), (1, "eye_R")):
        P = co[eye & (np.sign(co[:, 0]) == s)]
        lm[nm] = P.mean(0)
        lm[nm + "_r"] = float(np.ptp(P[:, 2]) * 0.5)
    head = coat & (L.wsum(W, names, ["Head"]) > 0.5)
    lm["nose"] = co[np.argmax(np.where(head, co[:, 1], -9))]
    lm["head_top"] = float(co[head & (np.abs(co[:, 0]) < 0.005), 2].max())
    jaw = coat & (L.wsum(W, names, ["Jaw"]) > 0.3)
    lm["chin_z"] = float(co[jaw, 2].min())
    # dorsal line of the trunk: bone heads from the tail root to the neck (y -> z)
    b = arm.data.bones
    line = sorted([(float(b[n].head_local.y), float(b[n].head_local.z)) for n in
                   ("Tail_01", "Pelvis", "Spine_01", "Spine_02", "Chest", "Neck", "Head")])
    lm["spine_y"] = np.array([p[0] for p in line])
    lm["spine_z"] = np.array([p[1] for p in line])
    return lm


# ------------------------------------------------------------------------------------------------
# Textures
# ------------------------------------------------------------------------------------------------
def lum(c):
    return c[..., 0] * 0.2126 + c[..., 1] * 0.7152 + c[..., 2] * 0.0722


def mix(a, b, t):
    t = t[..., None] if np.ndim(t) == a.ndim - 1 else t
    return a * (1 - t) + b * t


def coat_fields(mesh, W, names, co):
    nrm = np.empty(len(co) * 3, np.float32)
    mesh.data.vertices.foreach_get("normal", nrm)
    f = {"pos": co, "nrm": nrm.reshape(-1, 3),
         "w1": np.stack([L.wsum(W, names, L.HEAD), L.wsum(W, names, L.TAIL), L.wsum(W, names, L.FORE)], 1),
         "w2": np.stack([L.wsum(W, names, L.HIND), L.wsum(W, names, L.EARS), L.wsum(W, names, L.PAWS)], 1)}
    return f


class Tex:
    """Per-texel geometry of the coat texture, plus analysis of the original albedo."""

    def __init__(self, maps, albedo_srgb, lm):
        self.v = maps["valid"]
        self.core = maps.get("core", self.v)   # texels the surface really covers (no bake margin)
        self.P = maps["pos"]
        self.N = maps["nrm"] / np.maximum(np.linalg.norm(maps["nrm"], axis=2, keepdims=True), 1e-6)
        self.head, self.tail, self.fore = [maps["w1"][..., i] for i in range(3)]
        self.hind, self.ears, self.paws = [maps["w2"][..., i] for i in range(3)]
        self.legs = np.clip(self.fore + self.hind, 0, 1)
        self.trunk = np.clip(1 - self.head - self.tail - self.legs, 0, 1)
        self.lm = lm
        x, y, z = self.P[..., 0], self.P[..., 1], self.P[..., 2]
        self.x, self.y, self.z = x, y, z
        self.dz = z - np.interp(y, lm["spine_y"], lm["spine_z"])  # height above the dorsal line
        self.orig = L.srgb_to_lin(albedo_srgb[..., :3])
        self.alpha = albedo_srgb[..., 3]
        Lo = lum(self.orig)
        self.Lo = Lo
        Lf = L.masked_blur(Lo, self.core, 3)
        self.detail = np.clip(Lo / np.maximum(Lf, 1e-4), 0.55, 1.6)  # fur strands only
        self.Lb = Lf
        broad = L.masked_blur(self.orig, self.core, 3)
        bs = L.lin_to_srgb(broad)
        mxc, mnc = bs.max(2), bs.min(2)
        self.sat = (mxc - mnc) / np.maximum(mxc, 1e-4)
        self.white0 = L.smoothstep(0.62, 0.80, mxc) * (1 - L.smoothstep(0.10, 0.22, self.sat))
        self.pink0 = L.smoothstep(0.06, 0.14, bs[..., 0] - bs[..., 1]) * L.smoothstep(0.02, 0.08, bs[..., 2] - bs[..., 1] + 0.06) \
            * L.smoothstep(0.35, 0.5, mxc) * (self.head > 0.3)
        Lref = L.masked_blur(Lo, self.core, 24)
        self.dark0 = np.clip((Lref - Lf) / np.maximum(Lref, 1e-4), -0.5, 1.0)  # original stripes (darker than area)
        self.pts = self.P.reshape(-1, 3)

    def noise(self, freq, oct=3, seed=0):
        return L.fbm(self.pts, freq, oct, seed).reshape(self.v.shape)

    # --- anatomical masks (all smooth, 0..1) ---
    def ventral(self, top=-0.025, bottom=-0.075):
        return L.smoothstep(top, bottom, self.dz) * np.clip(self.trunk + self.legs * 0.0, 0, 1)

    def face_front(self):
        lm = self.lm
        return L.smoothstep(lm["eye_L"][1] - 0.035, lm["eye_L"][1] - 0.005, self.y) * (self.head > 0.4)

    def muzzle(self, rx=0.024, rz=0.020, drop=0.012):
        lm = self.lm
        n = lm["nose"]
        d = ((self.x / rx) ** 2 + ((self.z - (n[2] - drop)) / rz) ** 2)
        return (1 - L.smoothstep(0.7, 1.15, d)) * L.smoothstep(n[1] - 0.045, n[1] - 0.025, self.y) * (self.head > 0.3)

    def chin_throat(self):
        lm = self.lm
        return L.smoothstep(lm["nose"][2] - 0.012, lm["nose"][2] - 0.03, self.z) * L.smoothstep(0.08, 0.13, self.y) \
            * (1 - self.legs)

    def blaze(self, w_bottom=0.010, w_top=0.004, z_top_frac=0.6):
        """White stripe from the nose bridge up the forehead between the eyes (Oreo)."""
        lm = self.lm
        z0 = lm["nose"][2]
        z1 = z0 + (lm["head_top"] - z0) * z_top_frac
        t = np.clip((self.z - z0) / (z1 - z0), 0, 1)
        w = w_bottom + (w_top - w_bottom) * t
        m = (1 - L.smoothstep(w * 0.75, w * 1.25, np.abs(self.x))) * L.smoothstep(z1 + 0.004, z1 - 0.004, self.z)
        return m * L.smoothstep(z0 - 0.01, z0 + 0.002, self.z) * L.smoothstep(0.0, 0.3, self.N[..., 1] + 0.2) * (self.head > 0.5)

    def eye_ring(self, width=0.0035):
        out = 0
        for nm in ("eye_L", "eye_R"):
            c = self.lm[nm]
            r = self.lm[nm + "_r"]
            d = np.sqrt((self.x - c[0]) ** 2 + (self.y - c[1]) ** 2 * 0.3 + (self.z - c[2]) ** 2)
            out = np.maximum(out, 1 - L.smoothstep(width * 0.3, width, np.abs(d - r * 1.02)))
        return out * (self.head > 0.5)

    def rings(self, coord, wavelength, sharp=(0.55, 0.85), warp=0.6, seed=1):
        ph = coord / wavelength + warp * (self.noise(18, 2, seed) - 0.5) * 2
        s = 0.5 + 0.5 * np.sin(2 * np.pi * ph)
        return L.smoothstep(sharp[0], sharp[1], s)

    def outer(self):
        """Lateral (outward-facing) side of limbs and body."""
        return L.smoothstep(0.0, 0.6, np.abs(self.N[..., 0]) + 0.2 * self.N[..., 2])


def recolour_coat(cat, T):
    """Returns the new linear albedo (H, W, 3) for one cat."""
    det = T.detail
    if cat == "cheezit":
        ground = L.rgb255(222, 150, 88)
        stripe = L.rgb255(190, 106, 50)
        cream = L.rgb255(242, 222, 192)
        white = L.rgb255(246, 238, 226)
        # tabby structure: the original's own faint stripes, plus mackerel rings on legs and tail
        s_orig = np.clip(T.dark0 * 3.0, 0, 1)
        chest = L.smoothstep(0.0, 0.5, T.N[..., 1]) * L.smoothstep(0.04, 0.09, T.y) * (1 - T.head) * L.smoothstep(0.09, 0.14, T.z)
        leg_ring = np.clip(T.hind + T.fore * L.smoothstep(0.13, 0.09, T.z), 0, 1)   # forelegs ringed below the elbow only
        s_legs = T.rings(T.z, 0.021, warp=0.35, seed=3) * leg_ring * (1 - T.paws * 0.7) * T.outer()
        s_tail = T.rings(-T.y, 0.034, warp=0.25, seed=5) * T.tail
        s_body = T.rings(T.y, 0.030, sharp=(0.62, 0.9), warp=0.8, seed=7) * T.trunk * L.smoothstep(-0.04, 0.0, T.dz) \
            * L.smoothstep(0.08, 0.04, T.y) * 0.5
        s = np.clip(np.maximum.reduce([s_orig * 0.8 * (1 - chest), s_legs * 0.85, s_tail * 0.75, s_body]), 0, 1)
        base = mix(np.broadcast_to(ground, T.orig.shape), np.broadcast_to(stripe, T.orig.shape), s)
        base = base * (0.92 + 0.16 * T.noise(30, 3, 11))[..., None]
        # long-haired cream: ruff, chest, belly, inner legs; white muzzle and chin
        ruff = np.maximum(T.chin_throat() * 0.95, chest * 0.9)
        crm = np.clip(np.maximum.reduce([T.ventral(-0.03, -0.08) * 0.85, ruff, T.white0 * 0.9,
                                         T.legs * (1 - T.outer()) * 0.45, T.paws * 0.5]), 0, 1)
        col = mix(base, np.broadcast_to(cream, base.shape), crm)
        wht = np.clip(np.maximum(T.muzzle(0.022, 0.018) * 0.95, T.white0 * T.head * 0.8), 0, 1)
        col = mix(col, np.broadcast_to(white, base.shape), wht)
        # pink inner ears (the original's pink is close to the new coat hue, so mask it geometrically)
        inner = T.ears * L.smoothstep(0.15, 0.55, T.N[..., 1])
        col = mix(col, np.broadcast_to(L.rgb255(228, 170, 168), col.shape), inner * 0.8)
        col = col * (det ** 1.1)[..., None]
    elif cat == "oreo":
        ground = L.rgb255(112, 100, 86)   # ticked brown-grey (agouti), oreo.jpg / oreo2.jpg
        tick = L.rgb255(58, 52, 46)
        pale = L.rgb255(176, 162, 140)
        stripe = L.rgb255(34, 30, 27)
        white = L.rgb255(240, 240, 236)
        orange = L.rgb255(200, 156, 112)
        # agouti ticking: high-frequency mottling between pale and dark hair tips
        n1 = T.noise(260, 2, 21)
        base = mix(np.broadcast_to(ground, T.orig.shape), np.broadcast_to(tick, T.orig.shape), np.clip(n1 * 1.4 - 0.3, 0, 1) * 0.7)
        base = mix(base, np.broadcast_to(pale, T.orig.shape), np.clip(T.noise(140, 2, 22) * 1.6 - 1.0, 0, 1) * 0.6)
        # stripes: the original layout (softened) on the head; broken mackerel on the body; rings on legs and tail
        s_head = np.clip(T.dark0 * 1.0, 0, 1) * T.head * (1 - T.ears)
        # forehead "M": thin vertical lines above the eyes
        lm = T.lm
        fore = T.head * (1 - T.ears) * L.smoothstep(lm["eye_L"][2] + 0.006, lm["eye_L"][2] + 0.016, T.z) * L.smoothstep(-0.1, 0.4, T.N[..., 1])
        s_head = np.maximum(s_head, T.rings(T.x + 0.002, 0.0085, sharp=(0.6, 0.85), warp=0.15, seed=30) * fore)
        brk = L.smoothstep(0.35, 0.6, T.noise(45, 2, 32))            # breaks the bars into mackerel dashes
        s_body = T.rings(T.y, 0.021, sharp=(0.42, 0.72), warp=1.1, seed=31) * T.trunk * (0.55 + 0.45 * brk)
        spine = (1 - L.smoothstep(0.005, 0.012, np.abs(T.x))) * L.smoothstep(-0.01, 0.01, T.dz) * T.trunk
        s_orig_body = np.clip(T.dark0 * 1.2, 0, 1) * T.trunk * 0.45
        s_legs = T.rings(T.z, 0.020, sharp=(0.62, 0.88), warp=0.4, seed=33) * T.legs * T.outer() * 0.75
        tail_t = np.clip((-T.y - 0.15) / 0.25, 0, 1)
        s_tail = T.rings(-T.y, 0.028, sharp=(0.5, 0.78), warp=0.15, seed=35) * T.tail
        tip = L.smoothstep(0.86, 0.96, tail_t) * T.tail
        s = np.clip(np.maximum.reduce([s_head, s_body * 0.92, spine * 0.8, s_orig_body, s_legs, s_tail, tip]), 0, 1)
        col = mix(base, np.broadcast_to(stripe, base.shape), s)
        # muted cream-orange patch where the original has its brown hip patch (oreo2.jpg)
        bs = L.lin_to_srgb(T.orig)
        warm = L.smoothstep(0.03, 0.08, bs[..., 0] - bs[..., 2]) * (1 - T.white0) * (1 - T.head)
        warm = L.masked_blur(warm, T.core, 6)
        col = mix(col, orange * (0.8 + 0.4 * T.noise(40, 2, 37))[..., None], np.clip(warm * 1.3, 0, 0.85))
        # white: the original bib/belly/legs/muzzle plus the forehead blaze
        wm = np.clip(np.maximum.reduce([T.white0, T.blaze(0.0135, 0.006, 0.78), T.muzzle(0.026, 0.022) * 0.9]), 0, 1)
        col = mix(col, np.broadcast_to(white, col.shape), wm)
        # dark eyeliner
        col = mix(col, np.broadcast_to(stripe * 0.6, col.shape), T.eye_ring(0.003) * 0.85)
        col = col * (det ** 1.2)[..., None]
    else:  # tokoyami
        black = L.rgb255(24, 21, 20)
        rust = L.rgb255(48, 36, 30)         # sun-bleached brown sheen of a black coat
        white = L.rgb255(232, 232, 226)
        r = np.clip(T.noise(9, 3, 41) * 1.6 - 0.5, 0, 1) * L.smoothstep(-0.03, 0.02, T.dz) * (1 - T.legs * 0.6)
        col = mix(np.broadcast_to(black, T.orig.shape), np.broadcast_to(rust, T.orig.shape), (r * 0.8 + T.head * 0.25) * (1 - T.ears))
        col = col * (det ** (1.8 - 0.8 * T.ears))[..., None]  # let the fur strands read on the near-black coat
        # inner ears: dark rosy brown skin
        inner = T.ears * L.smoothstep(0.1, 0.6, T.N[..., 1])
        col = mix(col, np.broadcast_to(L.rgb255(38, 29, 28), col.shape), inner * 0.5)
        # the white throat patch from the original, plus a small locket lower on the chest
        lock = np.exp(-(((T.x) / 0.008) ** 2 + ((T.z - (T.lm["chin_z"] - 0.075)) / 0.006) ** 2)) \
            * L.smoothstep(0.0, 0.3, T.N[..., 1]) * (1 - T.head) * (1 - T.legs)
        wm = np.clip(np.maximum(T.white0, lock * (0.5 + 0.5 * T.noise(200, 2, 43))), 0, 1)
        col = mix(col, np.broadcast_to(white, col.shape) * det[..., None], wm)
    # nose leather and ear skin keep their original colour
    col = mix(col, T.orig, np.clip(T.pink0, 0, 1))
    return col


def recolour_eye(cat, img):
    a = img.copy()
    s = a[..., :3]
    lin = L.srgb_to_lin(s)
    Lm = lum(lin)
    iris = L.smoothstep(0.01, 0.04, Lm) * (1 - L.smoothstep(0.55, 0.8, Lm))  # not pupil / not glint
    tint = {"cheezit": L.rgb255(224, 158, 40), "oreo": L.rgb255(184, 140, 62), "tokoyami": L.rgb255(206, 210, 118)}[cat]
    ref = np.median(Lm[iris > 0.5]) if (iris > 0.5).any() else 0.2
    new = tint[None, None, :] * (Lm / max(ref, 1e-4))[..., None] * lum(tint[None, None, :])[..., None] / max(lum(tint), 1e-4)
    new = tint[None, None, :] * (Lm / max(ref, 1e-4))[..., None]
    if cat == "oreo":
        # hazel: a faint green ring around the pupil, golden toward the rim (oreo_face.jpg)
        h, w = Lm.shape
        yy, xx = np.mgrid[0:h, 0:w]
        rr = np.sqrt(((xx - w / 2) / (w / 2)) ** 2 + ((yy - h / 2) / (h / 2)) ** 2)
        green = L.rgb255(150, 150, 70)
        new = mix(new, green[None, None, :] * (Lm / max(ref, 1e-4))[..., None], (1 - L.smoothstep(0.15, 0.5, rr)) * 0.5)
    out = mix(lin, new, iris * 0.85)
    a[..., :3] = L.lin_to_srgb(out)
    return a


def stage_textures(cat, arm, mesh, W, names, co, lm, workdir):
    mats = mesh.data.materials
    coat = mats[0]
    tex_nodes = [n for n in coat.node_tree.nodes if n.type == "TEX_IMAGE" and n.image and "albedo" in n.image.name]
    img = tex_nodes[0].image
    size = img.size[0]
    cache = os.path.join(workdir, "maps2_%s_%d.npz" % (cat, size))
    if os.path.exists(cache):
        maps = dict(np.load(cache))
    else:
        maps = L.bake_vertex_fields(mesh, coat_fields(mesh, W, names, co), size)
        np.savez_compressed(cache, **maps)
    src = L.image_array(img)
    T = Tex(maps, src, lm)
    new = recolour_coat(cat, T)
    out = src.copy()
    v = T.v
    core = maps["core"]
    # recolour the texels the surface really covers, then grow them into the island padding (no fringe at seams)
    new_s = L.dilate_fill(L.lin_to_srgb(new), core, v, 24)
    out[..., :3] = np.where(v[..., None], new_s, src[..., :3])
    L.set_image_array(img, np.clip(out, 0, 1))
    REPORT["coat_mean_srgb_before"] = [round(float(x), 3) for x in src[v][:, :3].mean(0)]
    REPORT["coat_mean_srgb_after"] = [round(float(x), 3) for x in out[v][:, :3].mean(0)]
    # eyes
    eye_img = next(n.image for n in mats[1].node_tree.nodes if n.type == "TEX_IMAGE" and n.image)
    L.set_image_array(eye_img, np.clip(recolour_eye(cat, L.image_array(eye_img)), 0, 1))
    if cat == "cheezit":
        # fur cards: same apricot as the coat (keep the strand alpha), sheen tinted to the coat instead of white-ish
        cards = mats[3]
        cimg = next(n.image for n in cards.node_tree.nodes if n.type == "TEX_IMAGE" and n.image)
        c = L.image_array(cimg)
        lin = L.srgb_to_lin(c[..., :3])
        Lc = lum(lin)
        ref = np.median(Lc[c[..., 3] > 0.3]) if (c[..., 3] > 0.3).any() else 0.5
        tgt = L.rgb255(238, 200, 156)
        c[..., :3] = L.lin_to_srgb(tgt[None, None, :] * (Lc / max(ref, 1e-4))[..., None])
        L.set_image_array(cimg, np.clip(c, 0, 1))
        for m in (coat, cards):
            bsdf = next(n for n in m.node_tree.nodes if n.type == "BSDF_PRINCIPLED")
            bsdf.inputs["Sheen Tint"].default_value = (0.86, 0.62, 0.40, 1.0)
            bsdf.inputs["Sheen Weight"].default_value = 0.6
    if cat == "tokoyami":
        bsdf = next(n for n in coat.node_tree.nodes if n.type == "BSDF_PRINCIPLED")
        REPORT["tokoyami_sheen"] = "unchanged"


# ------------------------------------------------------------------------------------------------
# Shape (rest-pose vertex edits driven by skin weights; the skeleton and bind pose are unchanged)
# ------------------------------------------------------------------------------------------------
SHAPE = {
    # radial scale of the limb cross-section, belly fill (m), trunk widening, neck ruff, tail, ear scale
    "cheezit": dict(fore=1.5, hind=1.3, paw=1.18, belly=0.016, trunk=1.10, ruff=1.22, tail=1.18, ears=(1.0, 1.0)),
    "oreo": dict(fore=1.16, hind=1.10, paw=1.08, belly=0.009, trunk=1.03, ruff=1.0, tail=1.05, ears=(1.04, 1.03)),
    "tokoyami": dict(fore=1.16, hind=1.10, paw=1.08, belly=0.008, trunk=1.03, ruff=1.0, tail=1.05, ears=(1.12, 1.06)),
}


def seg_radial(co, h, t):
    d = t - h
    ln2 = max(float(d @ d), 1e-12)
    s = np.clip(((co - h) @ d) / ln2, 0, 1)
    proj = h + s[:, None] * d
    r = co - proj
    dh = d / math.sqrt(ln2)
    return r - (r @ dh)[:, None] * dh[None, :]


def stage_shape(cat, arm, mesh, W, names, co, lm):
    p = SHAPE[cat]
    bones = arm.data.bones
    disp = np.zeros_like(co)
    gi = {n: i for i, n in enumerate(names)}

    def add_radial(bnames, factor, axes=(1, 1, 1)):
        for bn in bnames:
            if bn not in gi:
                continue
            b = bones[bn]
            r = seg_radial(co, np.array(b.head_local), np.array(b.tail_local))
            disp[:] += W[:, gi[bn], None] * (factor - 1) * r * np.array(axes)[None, :]

    legs_upper = [b for b in L.FORE + L.HIND if b not in L.PAWS]
    add_radial([b for b in legs_upper if b in L.FORE], p["fore"])
    add_radial([b for b in legs_upper if b in L.HIND], p["hind"])
    add_radial(L.PAWS, p["paw"], axes=(1, 1, 0))
    add_radial(L.TAIL, p["tail"])
    # trunk: widen sideways and fill the tucked-up belly (cats carry a low belly / primordial pouch)
    trunk_w = L.wsum(W, names, ["Pelvis", "Spine_01", "Spine_02", "Chest"])
    zs = np.interp(co[:, 1], lm["spine_y"], lm["spine_z"])
    dz = co[:, 2] - zs
    vent = L.smoothstep(-0.02, -0.10, dz)
    waist = np.exp(-((co[:, 1] - 0.0) / 0.075) ** 2)
    disp[:, 0] += trunk_w * (p["trunk"] - 1) * co[:, 0]
    disp[:, 2] -= trunk_w * vent * waist * p["belly"]
    # neck ruff (Cheezit): puff the ventral/lateral neck and chest outward from the neck axis
    if p["ruff"] != 1.0:
        nw = L.wsum(W, names, ["Neck", "Chest"]) * L.smoothstep(0.03, -0.02, dz)
        r = seg_radial(co, np.array(bones["Chest"].head_local), np.array(bones["Head"].head_local))
        disp += nw[:, None] * (p["ruff"] - 1) * r
    # ears: scale about the ear root (width, height)
    sx, sz = p["ears"]
    for e in L.EARS:
        b = bones[e]
        h = np.array(b.head_local)
        w = W[:, gi[e]]
        rel = co - h
        disp += w[:, None] * rel * np.array([sx - 1, sx - 1, sz - 1])[None, :]
    # smooth the displacement over the mesh so neighbouring weight regions blend (no creases at weight borders).
    # Work on welded vertices: the GLB splits vertices along UV seams, and both copies must move together.
    _, uid = np.unique(np.round(co / 1e-5).astype(np.int64), axis=0, return_inverse=True)
    uid = uid.ravel()
    nu = uid.max() + 1
    cnt = np.bincount(uid, minlength=nu).astype(np.float32)[:, None]
    ud = np.zeros((nu, 3), np.float32)
    np.add.at(ud, uid, disp)
    ud /= cnt
    ev = np.empty(len(mesh.data.edges) * 2, np.int64)
    mesh.data.edges.foreach_get("vertices", ev)
    ev = uid[ev.reshape(-1, 2)]
    ev = ev[ev[:, 0] != ev[:, 1]]
    deg = np.bincount(ev.ravel(), minlength=nu).astype(np.float32)[:, None]
    has = deg[:, 0] > 0
    for _ in range(12):
        acc = np.zeros_like(ud)
        np.add.at(acc, ev[:, 0], ud[ev[:, 1]])
        np.add.at(acc, ev[:, 1], ud[ev[:, 0]])
        ud[has] = 0.5 * ud[has] + 0.5 * acc[has] / deg[has]
    disp = ud[uid]
    new = co + disp
    # never push anything below the original floor contact
    low = co[:, 2] < 0.012
    new[low, 2] = co[low, 2]
    # eyes and whiskers ride on the head only; leave them exactly in place
    keep = L.material_vertex_mask(mesh, 1) | L.material_vertex_mask(mesh, 2)
    new[keep] = co[keep]
    L.set_co(mesh, new)
    d = np.linalg.norm(disp, axis=1)
    REPORT["shape"] = dict(params=p, max_disp_cm=round(float(d.max() * 100), 2), mean_disp_cm=round(float(d.mean() * 100), 3),
                           bounds_before=[[round(float(x), 4) for x in co.min(0)], [round(float(x), 4) for x in co.max(0)]],
                           bounds_after=[[round(float(x), 4) for x in new.min(0)], [round(float(x), 4) for x in new.max(0)]])


# ------------------------------------------------------------------------------------------------
def main():
    a = sys.argv[sys.argv.index("--") + 1:]
    cat, src, out = a[0], a[1], a[2]
    stages = set((a[3] if len(a) > 3 else "tex,shape,anim").split(","))
    src_abs = os.path.abspath(src)
    if os.path.abspath(out) == src_abs or os.path.normcase(os.path.dirname(os.path.abspath(out))).endswith(os.path.normcase(os.path.join("Models", "Cats"))):
        raise SystemExit("refusing to write into Models/Cats (source models are read-only)")
    workdir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "logs", "cats_cache")
    os.makedirs(workdir, exist_ok=True)
    arm, mesh = L.load_cat(src)
    W, names = L.vertex_weights(mesh)
    co = L.get_co(mesh)
    lm = landmarks(arm, mesh, W, names, co)
    REPORT["cat"] = cat
    REPORT["stages"] = sorted(stages)
    if "tex" in stages:
        stage_textures(cat, arm, mesh, W, names, co, lm, workdir)
    if "shape" in stages:
        stage_shape(cat, arm, mesh, W, names, co, lm)
    if "anim" in stages:
        REPORT["anim"] = A.stage_animation(cat, arm, mesh)
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    L.export_cat(out)
    with open(os.path.splitext(out)[0] + "_changes.json", "w") as f:
        json.dump(REPORT, f, indent=1, default=lambda o: o.tolist() if hasattr(o, "tolist") else str(o))
    print("IMPROVE_DONE", cat, out)


main()
