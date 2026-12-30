"""Grow strand fur (a groom) on a cat GLB for Unreal's Groom system.

    blender -b --python tools/cats/groom.py -- <in.glb> <out.fur> [--body-glb <out.glb>] [--seed N] [--density F]

Writes <out.fur>, a small binary groom (format below) that the editor imports as a UGroomAsset
(UCatEditorLibrary::ImportCatFur) and binds to the cat's skeletal mesh, so every hair is rooted in the skin and
follows it. With --body-glb it also writes the GLB without its alpha-cut fur cards (the strands replace them). Shell fur that
shells.py added is taken off the input first, so this runs on Models/Cats/cheezit.glb as it is.

  * roots: area-weighted on the coat (the sheen material), denser where the fur is long; a fur length per bone (plume on
    the tail, ruff on neck and chest, britches on the thighs, short on legs, head and paws); none on the eyes,
    nose leather, inner ears and paw pads;
  * shape: each hair leaves the skin at a lift angle and lies down along the flow (spine -> tail, limbs -> paws,
    out along the tail, gravity on the flanks); hairs gather into clumps around guide hairs toward the tips, with
    a little frizz; no hair passes through the body (every point is pushed back above the skin);
  * colour: the coat albedo under the root (lightly blurred: stripes carry through), a touch darker at the root
    and paler at the tip, a small per-hair variation; width tapers root -> tip.

.fur format (little endian): b"CATFUR01", u32 curves, u32 points, u32 count[curves], f32 pos[points][3] (Unreal
mesh space, cm), f32 width[points] (cm), f32 color[points][3] (linear), f32 root_uv[curves][2] (glTF UV), i32
clump[curves]. Models/House is never written.
"""
import math
import os
import struct
import sys

import bpy
import numpy as np
from mathutils import Vector
from mathutils.bvhtree import BVHTree
from mathutils.kdtree import KDTree

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import catlib as L  # noqa: E402
import furcards as FC  # noqa: E402
import furcards as FC  # noqa: E402  (flow direction, coat image and albedo sampling are shared)

# hair length (m) per bone; a root's length is the weight-blended value
HAIR_LEN = {
    # tail: short where it leaves the rump, fullest toward the tip (the photos: a slim base, a soft plume at the end)
    "Tail_01": 0.022, "Tail_02": 0.032, "Tail_03": 0.040, "Tail_04": 0.044, "Tail_05": 0.042,
    "Pelvis": 0.034, "Thigh_L": 0.036, "Thigh_R": 0.036, "Shin_L": 0.022, "Shin_R": 0.022,
    "Hock_L": 0.012, "Hock_R": 0.012, "HindPaw_L": 0.007, "HindPaw_R": 0.007,
    "Spine_01": 0.028, "Spine_02": 0.028, "Chest": 0.036, "Neck": 0.032,
    "Scapula_L": 0.022, "Scapula_R": 0.022, "UpperArm_L": 0.018, "UpperArm_R": 0.018,
    "Forearm_L": 0.012, "Forearm_R": 0.012, "Paw_L": 0.007, "Paw_R": 0.007,
    "Head": 0.010, "Jaw": 0.014, "Ear_L": 0.005, "Ear_R": 0.005, "Root": 0.028,
}
# lift off the skin at the root (deg) and how far a hair bends down toward the skin by its tip (deg)
# (tail hair lies back along the tail toward the tip: a low lift, not a bottlebrush)
LIFT = {"tail": 28.0, "ruff": 24.0, "britches": 26.0, "body": 16.0, "leg": 10.0, "head": 12.0}
DROOP = {"tail": 18.0, "ruff": 30.0, "britches": 30.0, "body": 26.0, "leg": 20.0, "head": 18.0}
# sideways scatter of the lie direction (rad) and the rest-pose gravity sag; none on the tail, which moves: a sag
# baked in the rest pose points the wrong way once the tail is raised and fans the hair out
SPREAD = {"tail": 0.20}
SAG = {"tail": 0.0}
# coverage: hair layers over the skin (count = COVER / (length x mean width) per m^2, clamped)
COVER, DENS_MIN, DENS_MAX = 4.0, 2.0e5, 9.0e5
W_ROOT, W_TIP = 0.00018, 0.00006          # strand width (m)
CLUMP_EVERY, CLUMP_R = 30, 0.006          # one guide per ~30 hairs; hairs join a guide within 6 mm
CLUMP_TIP = 0.55                          # pull toward the guide at the tip (0 = none)
CREAM = (242, 222, 192)
TIP_PALE, ROOT_DARK, VARY = 0.08, 0.90, 0.06
SKIN_OFF = 0.0006                         # every point stays this far above the skin (m)
MIN_LEN = 0.003
EYE_CLEAR = 0.010                        # hair within this of an eyeball must not cross its opening (m)
EYE_VIEW = 25.0                          # ... seen from up to this far (deg) off the eye's own direction


def args():
    a = sys.argv[sys.argv.index("--") + 1:]
    opts = {"seed": 11, "density": 1.0, "body-glb": None}
    pos = []
    i = 0
    while i < len(a):
        if a[i].startswith("--"):
            k = a[i][2:]
            opts[k] = a[i + 1] if k == "body-glb" else float(a[i + 1])
            i += 2
        else:
            pos.append(a[i])
            i += 1
    return pos, opts


def mat_roles(me):
    """Material slot roles from the material data (glTF import): alpha-blended = fur cards, coat (clearcoat) =
    eye, sheen = coat. Returns (coat slots, eye slots, card slots)."""
    coat, eye, card = set(), set(), set()
    for i, m in enumerate(me.materials):
        if m is None or not m.use_nodes:
            continue
        bsdf = next((n for n in m.node_tree.nodes if n.type == "BSDF_PRINCIPLED"), None)
        if getattr(m, "surface_render_method", "DITHERED") == "BLENDED":
            card.add(i)
        elif bsdf is not None and bsdf.inputs["Coat Weight"].default_value > 0:
            eye.add(i)
        elif bsdf is not None and (bsdf.inputs["Sheen Weight"].default_value > 0 or bsdf.inputs["Sheen Weight"].is_linked):
            coat.add(i)
    if not coat:
        raise SystemExit("no coat material (sheen) found")
    return coat, eye, card


def mesh_arrays(ob):
    me = ob.data
    me.calc_loop_triangles()
    tris = me.loop_triangles
    nt = len(tris)
    tv = np.empty(nt * 3, np.int32)
    tris.foreach_get("vertices", tv)
    tl = np.empty(nt * 3, np.int32)
    tris.foreach_get("loops", tl)
    tm = np.empty(nt, np.int32)
    tris.foreach_get("material_index", tm)
    vn = np.empty(len(me.vertices) * 3, np.float32)
    me.vertices.foreach_get("normal", vn)
    uv = np.empty(len(me.loops) * 2, np.float32)
    me.uv_layers.active.data.foreach_get("uv", uv)
    return tv.reshape(nt, 3), tl.reshape(nt, 3), tm, vn.reshape(-1, 3), uv.reshape(-1, 2)


def region(wmap):
    def w(bones):
        return sum(wmap.get(b, 0.0) for b in bones)
    if w(L.TAIL) > 0.5:
        return "tail"
    if w(["Neck", "Chest"]) > 0.5:
        return "ruff"
    if w(["Pelvis", "Thigh_L", "Thigh_R"]) > 0.5:
        return "britches"
    if w(["Head", "Jaw", "Ear_L", "Ear_R"]) > 0.5:
        return "head"
    if w(L.FORE + L.HIND) > 0.5:
        return "leg"
    return "body"


def nose_leather(ob, tv, tl, uv, co, hw):
    """Head triangles whose coat colour is the nose's pink (blue above green, red well above it: unlike the orange,
    cream or white fur), plus 2.5 mm around them."""
    img = FC.coat_image(ob.data)
    px = np.array(img.pixels[:]).reshape(img.size[1], img.size[0], 4)[..., :3]
    tuv = uv[tl].mean(1)
    c = px[np.clip(((tuv[:, 1] % 1) * img.size[1]).astype(int), 0, img.size[1] - 1),
           np.clip(((tuv[:, 0] % 1) * img.size[0]).astype(int), 0, img.size[0] - 1)]
    cen = co[tv].mean(1)
    pink = (hw > 0.5) & (c[:, 2] > c[:, 1] + 0.02) & (c[:, 0] > c[:, 1] + 0.12)
    if not pink.any():
        return pink
    kd = KDTree(int(pink.sum()))
    for i, p in enumerate(cen[pink]):
        kd.insert(Vector(p), i)
    kd.balance()
    near = np.array([kd.find(Vector(p))[2] < 0.0025 if hw[k] > 0.5 else False for k, p in enumerate(cen)])
    return pink | near


def muzzle_weight(co, W, names):
    """Per vertex, 0..1: the front of the muzzle (the box fur_faces leaves bare when muzzle=True), with soft edges."""
    hw = L.wsum(W, names, ["Head", "Jaw"])
    y0 = co[hw > 0.5, 1].max()
    return (L.smoothstep(y0 - 0.014, y0 - 0.008, co[:, 1]) * (1 - L.smoothstep(0.010, 0.016, np.abs(co[:, 0])))
            * L.smoothstep(0.3, 0.6, hw))


def fur_faces(ob, W, names, eyes=True, muzzle=True):
    """The furred triangles: coat faces with a fur length, minus the eyes' surroundings (unless eyes=False), the nose
    leather and lips (the front of the muzzle; with muzzle=False only the nose leather, by its colour), inner ears
    and paw pads. Returns (tv, tl, uv, vn, co, vlen per vertex, area, keep per triangle)."""
    tv, tl, tm, vn, uv = mesh_arrays(ob)
    co = L.get_co(ob)
    vlen = W @ np.array([HAIR_LEN.get(nm, 0.0) for nm in names])
    a, b, c = co[tv[:, 0]], co[tv[:, 1]], co[tv[:, 2]]
    area = 0.5 * np.linalg.norm(np.cross(b - a, c - a), axis=1)
    fn = np.cross(b - a, c - a)
    fn /= np.linalg.norm(fn, axis=1, keepdims=True) + 1e-12
    cen = (a + b + c) / 3
    tlen = vlen[tv].mean(1)
    coat, eye, _ = mat_roles(ob.data)
    keep = np.isin(tm, list(coat)) & (tlen >= MIN_LEN)
    # eyes: nothing within 5 mm of the eye material
    eye_v = np.unique(tv[np.isin(tm, list(eye))].ravel())
    if len(eye_v) and eyes:
        kd = KDTree(len(eye_v))
        for i, v in enumerate(eye_v):
            kd.insert(Vector(co[v]), i)
        kd.balance()
        near_eye = np.array([kd.find(Vector(p))[2] < 0.005 if keep[k] else False for k, p in enumerate(cen)])
        keep &= ~near_eye
    hw = L.wsum(W, names, ["Head", "Jaw"])[tv].mean(1)
    # nose leather and lips: the very front of the muzzle
    if muzzle:
        bare = (hw > 0.5) & (cen[:, 1] > cen[hw > 0.5, 1].max() - 0.010) & (np.abs(cen[:, 0]) < 0.012)
    else:
        bare = nose_leather(ob, tv, tl, uv, co, hw)
    # inner ears (faces of the ear facing forward) and paw pads (paw faces facing down)
    ear = L.wsum(W, names, L.EARS)[tv].mean(1) > 0.4
    paws = L.wsum(W, names, L.PAWS)[tv].mean(1) > 0.4
    keep &= ~bare & ~(ear & (fn[:, 1] > 0.2)) & ~(paws & (fn[:, 2] < -0.4))
    return tv, tl, uv, vn, co, vlen, area, keep


def sample_roots(ob, W, names, rng, density):
    tv, tl, uv, vn, co, vlen, area, keep = fur_faces(ob, W, names)
    tlen = vlen[tv].mean(1)
    wmean = 0.5 * (W_ROOT + W_TIP)
    dens = np.clip(COVER / np.maximum(tlen * wmean, 1e-9), DENS_MIN, DENS_MAX) * density
    expect = np.where(keep, area * dens, 0.0)
    print("[groom] coat area %.3f m2, expected hairs %d" % (area[keep].sum(), int(expect.sum())))
    cnt = rng.poisson(expect)
    idx = np.repeat(np.arange(len(tv)), cnt)
    r1, r2 = rng.random(len(idx)), rng.random(len(idx))
    s = np.sqrt(r1)
    bary = np.stack([1 - s, s * (1 - r2), s * r2], 1)
    P = (co[tv[idx]] * bary[:, :, None]).sum(1)
    N = (vn[tv[idx]] * bary[:, :, None]).sum(1)
    N /= np.linalg.norm(N, axis=1, keepdims=True) + 1e-9
    UV = (uv[tl[idx]] * bary[:, :, None]).sum(1)
    WR = (W[tv[idx]] * bary[:, :, None]).sum(1)
    LEN = (vlen[tv[idx]] * bary).sum(1)
    return P, N, UV, WR, LEN


def tail_dir(wmap, bones, n):
    """Tail hair lies along the tail toward its tip: the weighted bone direction in the tangent plane (no gravity)."""
    g = np.zeros(3)
    for b, w in wmap.items():
        d = np.array(bones[b].tail_local - bones[b].head_local)
        g += w * d / (np.linalg.norm(d) + 1e-9)
    f = g - np.dot(g, n) * n
    ln = np.linalg.norm(f)
    return f / ln if ln > 1e-6 else FC.flow_dir(wmap, bones, np.zeros(3), n)


def grow(arm, P, N, WR, LEN, names, rng):
    """Base shape of every hair (before clumping): (n, k+1, 3) points, k from the length."""
    bones = arm.data.bones
    n = len(P)
    K = np.where(LEN > 0.02, 8, np.where(LEN > 0.008, 6, 4))
    kmax = 8
    pts = np.zeros((n, kmax + 1, 3))
    reg = []
    for i in range(n):
        wmap = {names[j]: float(WR[i, j]) for j in np.nonzero(WR[i] > 0.02)[0]}
        r = region(wmap)
        reg.append(r)
        nn = N[i]
        f = tail_dir(wmap, bones, nn) if r == "tail" else FC.flow_dir(wmap, bones, P[i], nn)
        ang = rng.normal(0, SPREAD.get(r, 0.22))
        sag = SAG.get(r, 0.20)
        b0 = np.cross(nn, f)
        f = f * math.cos(ang) + b0 * math.sin(ang)
        ln = LEN[i] * rng.uniform(0.8, 1.15)
        lift = math.radians(LIFT[r] + rng.uniform(-8, 8))
        droop = math.radians(DROOP[r] + rng.uniform(-8, 8))
        k = K[i]
        p = P[i].copy()
        pts[i, 0] = p
        for s in range(k):
            t = (s + 0.5) / k
            el = lift - droop * t
            d = f * math.cos(el) + nn * math.sin(el)
            d = d + np.array([0.0, 0.0, -sag * t]) * (ln / 0.03)
            d /= np.linalg.norm(d)
            p = p + d * ln / k
            pts[i, s + 1] = p
        pts[i, k + 1:] = p
    return pts, K, reg


def clump(P, N, pts, K, LEN, rng):
    """Gather hairs toward guide hairs: each hair takes on its guide's shape and moves toward it at the tip."""
    n = len(P)
    guides = np.nonzero(rng.random(n) < 1.0 / CLUMP_EVERY)[0]
    kd = KDTree(len(guides))
    for gi, h in enumerate(guides):
        kd.insert(Vector(P[h]), gi)
    kd.balance()
    cid = np.full(n, -1, np.int32)
    out = pts.copy()
    for i in range(n):
        co, gi, dist = kd.find(Vector(P[i]))
        if gi is None or dist > CLUMP_R:
            continue
        g = guides[gi]
        if g == i or np.dot(N[g], N[i]) < 0.7 or K[g] != K[i] or abs(LEN[g] - LEN[i]) > 0.5 * LEN[i]:
            continue
        cid[i] = gi
        k = K[i]
        t = np.linspace(0, 1, k + 1)[:, None]
        c = CLUMP_TIP * rng.uniform(0.6, 1.2) * t ** 1.6
        shape = pts[g, :k + 1] - pts[g, 0] + pts[i, 0]   # the guide's shape at this hair's root
        own = pts[i, :k + 1]
        mix = own + 0.5 * t * (shape - own)              # half-way to the guide's shape
        out[i, :k + 1] = mix + c * (pts[g, :k + 1] - mix)
        out[i, k + 1:] = out[i, k]
    for i in np.nonzero(cid < 0)[0]:
        cid[i] = len(guides) + i
    return out, cid


def frizz(pts, K, LEN, rng):
    n = len(pts)
    for i in range(n):
        k = K[i]
        t = np.linspace(0, 1, k + 1)[:, None]
        pts[i, :k + 1] += rng.normal(0, 1, (k + 1, 3)) * (0.015 * LEN[i]) * t ** 1.5
        pts[i, k + 1:] = pts[i, k]
    return pts


def collide(bvh, pts, K):
    """Root to tip: keep every point SKIN_OFF above the skin and each segment its length."""
    hit_n = 0
    for i in range(len(pts)):
        k = K[i]
        prev = pts[i, 0]
        for s in range(1, k + 1):
            seg = pts[i, s] - pts[i, s - 1]
            sl = float(np.linalg.norm(seg))
            p = prev + seg
            loc, nrm, _, _ = bvh.find_nearest(Vector(p))
            if loc is not None:
                q = np.array(loc)
                nv = np.array(nrm)
                h = float(np.dot(p - q, nv))
                if h < SKIN_OFF:
                    p = p + (SKIN_OFF - h) * nv
                    d = p - prev
                    p = prev + d / (np.linalg.norm(d) + 1e-12) * sl
                    hit_n += 1
            pts[i, s] = p
            prev = p
        pts[i, k + 1:] = pts[i, k]
    print("[groom] %d hair points pushed out of the body" % hit_n)
    return pts


def eye_clear(ob, bvh, pts, K):
    """Keep the eye openings clear: the collision above keeps hair out of the coat, not off the eyeballs, and head hair
    rooted just outside the eye keep-out lay across the eye (dark wedges over the iris, a half-closed look). Per eye
    (the eye material's vertices on each side of the head, sphere-fitted; it looks out along the mean of the lid rim
    around it), a point is over the opening when it is within EYE_CLEAR of the eyeball and either nothing of the coat
    lies between it and the eye's centre, or, seen from straight ahead of
    the eye or up to EYE_VIEW off it, it lies in front of the eyeball with no coat in between (hair hanging off the upper
    lid is behind the lid as seen from the eye's centre, yet in front of the eye from the camera). The hair is cut just
    before its first such point (a hair left with no segment keeps a short stub)."""
    tv, _, tm, _, _ = mesh_arrays(ob)
    _, eye, _ = mat_roles(ob.data)
    co = L.get_co(ob)
    ev = np.unique(tv[np.isin(tm, list(eye))].ravel())
    if not len(ev):
        return pts, K
    K = K.copy()
    cut = 0
    for side in (-1, 1):
        E = co[ev[np.sign(co[ev, 0]) == side]]
        if len(E) < 10:
            continue
        A = np.c_[2 * E, np.ones(len(E))]
        x = np.linalg.lstsq(A, (E ** 2).sum(1), rcond=None)[0]
        c, r = x[:3], math.sqrt(x[3] + x[:3] @ x[:3])
        dv = np.linalg.norm(co - c, axis=1)
        rim = co[~np.isin(np.arange(len(co)), ev) & (dv > 0.9 * r) & (dv < 1.25 * r)]
        o = rim.mean(0) - c
        o /= np.linalg.norm(o)
        u = np.cross(o, [0.0, 0.0, 1.0])
        u /= np.linalg.norm(u)
        w = np.cross(u, o)
        ca, sa = math.cos(math.radians(EYE_VIEW)), math.sin(math.radians(EYE_VIEW))
        views = [o] + [ca * o + sa * t for t in (u, -u, w, -w)]

        def over(p):
            q = p - c
            ql = float(np.linalg.norm(q))
            if ql > 1e-6 and bvh.ray_cast(Vector(c), Vector(q / ql), ql)[0] is None:
                return True                                   # in the opening as seen from the eye itself
            for v in views:
                b = float(q @ v)
                disc = b * b - (float(q @ q) - r * r)
                if b <= 0 or disc <= 0:
                    continue
                t = b - math.sqrt(disc)                       # back along the view to the eyeball
                if t > 0 and bvh.ray_cast(Vector(p), Vector(-v), t)[0] is None:
                    return True
            return False

        lo, hi = c - r - EYE_CLEAR, c + r + EYE_CLEAR
        near = np.nonzero(((pts > lo) & (pts < hi)).all(2).any(1))[0]
        for i in near:
            k = K[i]
            for s in range(1, k + 1):
                dl = float(np.linalg.norm(pts[i, s] - c))
                if dl > r + EYE_CLEAR:
                    continue
                if over(pts[i, s]):
                    K[i] = max(1, s - 1)
                    if s == 1:
                        pts[i, 1] = pts[i, 0] + (pts[i, 1] - pts[i, 0]) * 0.25
                    pts[i, K[i] + 1:] = pts[i, K[i]]
                    cut += 1
                    break
    print("[groom] %d hairs cut short of the eye openings" % cut)
    return pts, K


def colours(ob, UV, K, LEN, rng):
    img = FC.coat_image(ob.data)
    A = L.image_array(img)
    A = L.box_blur(A, max(1, img.size[0] // 512))
    h, w = A.shape[:2]
    x = np.clip(UV[:, 0] * w - 0.5, 0, w - 1.001)
    y = np.clip(UV[:, 1] * h - 0.5, 0, h - 1.001)
    x0, y0 = np.floor(x).astype(int), np.floor(y).astype(int)
    fx, fy = (x - x0)[:, None], (y - y0)[:, None]
    c = (A[y0, x0, :3] * (1 - fx) * (1 - fy) + A[y0, x0 + 1, :3] * fx * (1 - fy) +
         A[y0 + 1, x0, :3] * (1 - fx) * fy + A[y0 + 1, x0 + 1, :3] * fx * fy)
    root = L.srgb_to_lin(np.clip(c, 0, 1)) if not img.is_float else c
    root = root * rng.uniform(1 - VARY, 1 + VARY, (len(UV), 1))
    cream = L.srgb_to_lin(np.array(CREAM) / 255.0)
    return np.clip(root, 0, 1), cream


def body_bvh(ob):
    tv, _, tm, _, _ = mesh_arrays(ob)
    co = L.get_co(ob)
    coat, _, _ = mat_roles(ob.data)
    return BVHTree.FromPolygons([tuple(map(float, c)) for c in co], tv[np.isin(tm, list(coat))].tolist())


def write_fur(path, pts, K, cols_root, cream, UV, cid, mw):
    n = len(pts)
    counts = (K + 1).astype(np.uint32)
    P, Wd, C = [], [], []
    for i in range(n):
        k = K[i]
        t = np.linspace(0, 1, k + 1)
        p = pts[i, :k + 1]
        p = (mw[:3, :3] @ p.T).T + mw[:3, 3]           # world space (the glTF scene the game imports)
        P.append(np.stack([p[:, 0], -p[:, 1], p[:, 2]], 1) * 100.0)   # Blender -> Unreal: mirror Y, m -> cm
        Wd.append((W_ROOT + (W_TIP - W_ROOT) * t ** 1.2) * 100.0)
        shade = ROOT_DARK + (1 - ROOT_DARK) * np.minimum(t * 3, 1)
        pale = TIP_PALE * L.smoothstep(0.4, 1.0, t)
        C.append(cols_root[i] * shade[:, None] + (cream - cols_root[i]) * pale[:, None])
    P = np.concatenate(P).astype("<f4")
    Wd = np.concatenate(Wd).astype("<f4")
    C = np.clip(np.concatenate(C), 0, 1).astype("<f4")
    uv = np.stack([UV[:, 0], 1.0 - UV[:, 1]], 1).astype("<f4")   # Blender UV -> glTF UV (v down)
    with open(path, "wb") as f:
        f.write(b"CATFUR01")
        f.write(struct.pack("<II", n, len(P)))
        f.write(counts.astype("<u4").tobytes())
        f.write(P.tobytes())
        f.write(Wd.tobytes())
        f.write(C.tobytes())
        f.write(uv.tobytes())
        f.write(cid.astype("<i4").tobytes())
    lo, hi = P.min(0), P.max(0)
    print("[groom] wrote %s: %d hairs, %d points, bounds (cm) min %s max %s" % (path, n, len(P), lo.round(2), hi.round(2)))


def main():
    (src, dst), opts = args()
    house = os.path.normcase(os.path.abspath(os.path.join("Models", "House")))
    for p in (dst, opts["body-glb"]):
        if p and os.path.normcase(os.path.abspath(p)).startswith(house):
            raise SystemExit("refusing to write into Models/House")
    rng = np.random.default_rng(int(opts["seed"]))
    arm, ob = L.load_cat(src)
    import shells  # noqa: E402  (here, not at the top: shells imports this module)
    shells.strip_shells(ob)   # a cat with shell fur (shells.py): grow the strands on its body
    W, names = L.vertex_weights(ob)
    P, N, UV, WR, LEN = sample_roots(ob, W, names, rng, float(opts["density"]))
    print("[groom] roots", len(P))
    pts, K, reg = grow(arm, P, N, WR, LEN, names, rng)
    pts, cid = clump(P, N, pts, K, LEN, rng)
    pts = frizz(pts, K, LEN, rng)
    bvh = body_bvh(ob)
    pts = collide(bvh, pts, K)
    pts, K = eye_clear(ob, bvh, pts, K)
    cols, cream = colours(ob, UV, K, LEN, rng)
    mw = np.array(ob.matrix_world)
    write_fur(dst, pts, K, cols, cream, UV, cid, mw)
    if opts["body-glb"]:
        import bmesh
        bm = bmesh.new()
        bm.from_mesh(ob.data)
        _, _, card = mat_roles(ob.data)
        cards = [v for v in bm.verts if v.link_faces and all(f.material_index in card for f in v.link_faces)]
        bmesh.ops.delete(bm, geom=cards, context="VERTS")
        bm.to_mesh(ob.data)
        bm.free()
        ob.data.update()
        L.export_cat(opts["body-glb"])
        print("[groom] wrote body", opts["body-glb"], "(cards removed: %d verts)" % len(cards))


if __name__ == "__main__":
    main()
