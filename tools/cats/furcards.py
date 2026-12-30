"""Rebuild a long-haired cat's fur cards: thin, curved, tapered strand clumps that follow the coat's flow.

    blender -b --python tools/cats/furcards.py -- <in.glb> <out.glb> [--seed N] [--density F]

Replaces every face of the fur-card material (the one with alpha, slot 3 on Cheezit) with new cards and a new
strand atlas in the same image, so the GLB keeps its nodes, skin, materials and clips (game contract unchanged):

  * roots: area-weighted samples on the coat, with a fur length per bone (long plume on the tail, ruff on the
    neck and chest, britches on the thighs, short on the lower legs; none on the face, ears and paws);
  * shape: a 4-segment strip that leaves the skin at a lift angle and bends down along the flow direction
    (spine -> tail, limbs -> paws, tail -> tip, plus gravity on the flanks); 30% of the cards stand edge-on
    ("fins") so the silhouette stays fluffy from every side;
  * no card grows into another body part (ray-cast against the coat: armpits, between the legs);
  * shading: every card vertex gets the normal of the coat right under it (custom normals), so a card lights
    like the coat it lies on from either side; colour (COLOR_0, coat vertices white) = the blurred coat albedo
    under the vertex, lightened toward the cat's cream (more on the tail plume), times the strand atlas;
  * skinning: the root triangle's interpolated weights on every card vertex, so cards ride the coat.
Re-running on its own output is safe (old cards, colour attribute and material wiring are replaced).
In the game the cards use the CatFurCards master (picked by the glTF alphaMode): two-sided foliage with the
front normal on both faces, dithered alpha, no shadow casting. Models/House is never written.
"""
import math
import os
import sys

import bmesh
import bpy
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import catlib as L  # noqa: E402

CARD_MAT = 3
SEGS = 4
ATLAS = 1024
COLS = 4

# fur length (m) per bone; a root's length is the weight-blended value. 0 = no cards.
FUR_LEN = {
    "Tail_01": 0.040, "Tail_02": 0.048, "Tail_03": 0.052, "Tail_04": 0.054, "Tail_05": 0.050,
    "Pelvis": 0.030, "Thigh_L": 0.032, "Thigh_R": 0.032, "Shin_L": 0.016, "Shin_R": 0.016,
    "Hock_L": 0.0, "Hock_R": 0.0, "HindPaw_L": 0.0, "HindPaw_R": 0.0,
    "Spine_01": 0.026, "Spine_02": 0.026, "Chest": 0.032, "Neck": 0.034,
    "Scapula_L": 0.020, "Scapula_R": 0.020, "UpperArm_L": 0.0, "UpperArm_R": 0.0,
    "Forearm_L": 0.0, "Forearm_R": 0.0, "Paw_L": 0.0, "Paw_R": 0.0,
    "Head": 0.014, "Jaw": 0.012, "Ear_L": 0.0, "Ear_R": 0.0, "Root": 0.0,
}
# lift off the skin at the root (deg) and the extra volume of tail cards
LIFT = {"tail": 52.0, "ruff": 28.0, "britches": 30.0, "body": 18.0, "leg": 14.0, "head": 20.0}
# card width = W0 + WK * length (narrow locks, not flakes); COVER = layers of cards over the coat
CARD_W0, CARD_WK, COVER = 0.002, 0.15, 2.2
# card colour = coat under the card, lightened toward CREAM by LIGHTEN (+ LIGHTEN_TAIL x tail weight)
CREAM, LIGHTEN, LIGHTEN_TAIL = (242, 222, 192), 0.2, 0.18
MIN_LEN = 0.009


def args():
    a = sys.argv[sys.argv.index("--") + 1:]
    opts = {"seed": 7, "density": 1.0}
    pos = []
    i = 0
    while i < len(a):
        if a[i].startswith("--"):
            opts[a[i][2:]] = float(a[i + 1])
            i += 2
        else:
            pos.append(a[i])
            i += 1
    return pos, opts


# ------------------------------------------------------------------------------------------------
# strand atlas
# ------------------------------------------------------------------------------------------------
def strand_atlas(rng, size=ATLAS, cols=COLS):
    """RGBA atlas, `cols` clump variants side by side; v = 0 root (bottom row in Blender's image space), 1 tip.
    RGB is a near-white luminance (the hue comes from the vertex colour); alpha is the strand coverage."""
    h, wcol = size, size // cols
    v = (np.arange(h) + 0.5) / h
    x = np.arange(wcol) + 0.5
    rgb = np.zeros((h, size), np.float32)
    acc = np.zeros((h, size), np.float32)
    trans = np.ones((h, size), np.float32)
    for c in range(cols):
        n = 100 + 15 * c
        drift = rng.uniform(-0.12, 0.12) * wcol          # the clump leans a little to one side
        for _ in range(n):
            x0 = rng.normal(0.5, 0.22)
            while not 0.08 < x0 < 0.92:                    # resample (clipping piles strands up on the edges)
                x0 = rng.normal(0.5, 0.22)
            x0 *= wcol
            ln = rng.uniform(0.45, 1.0) ** 0.7            # strand length (fraction of the card), mostly long
            conv = rng.uniform(0.05, 0.4)                  # loose gathering toward the middle: ragged, not a feather
            tipx = 0.5 * wcol + drift + rng.normal(0, 0.15) * wcol
            curve = rng.uniform(-0.08, 0.08) * wcol
            t = np.clip(v / ln, 0, 1)
            cx = x0 + (tipx - x0) * conv * t ** 1.5 + curve * np.sin(math.pi * t)
            hw = rng.uniform(0.7, 1.5) * (1.0 - 0.7 * t)   # half width in px, tapering
            a = (1 - L.smoothstep(0.45, 1.0, t)) * L.smoothstep(0.0, 0.14, v)  # soft where it leaves the skin
            a = np.where(v <= ln, a, 0.0) * rng.uniform(0.7, 1.0)
            d = (x[None, :] - cx[:, None]) / hw[:, None]
            prof = np.exp(-0.5 * d * d) * a[:, None]
            lum = rng.uniform(0.85, 1.1) * (0.95 + 0.08 * v)[:, None]
            sl = slice(c * wcol, (c + 1) * wcol)
            rgb[:, sl] += prof * lum
            acc[:, sl] += prof
            trans[:, sl] *= 1 - np.clip(prof, 0, 1)
    alpha = 1 - trans
    # a thin under-layer right at the root so a card's base merges with the coat, rounded off toward the sides
    u = (np.arange(size) % wcol + 0.5) / wcol
    side = L.smoothstep(0.0, 0.3, u) * L.smoothstep(1.0, 0.7, u)
    under = (1 - L.smoothstep(0.0, 0.10, v))[:, None] * L.smoothstep(0.0, 0.03, v)[:, None] * side[None, :] * 0.45
    alpha = np.maximum(alpha, under)
    # soft envelope around each clump: thin strands vanish under mipmapping and a masked cut-off, so far cards
    # would shrink to hairlines; the envelope keeps the lock's shape and the game's dither makes it soft coverage
    env = L.box_blur(L.box_blur(alpha, 4), 4)
    alpha = 1 - (1 - alpha) * (1 - 0.6 * np.clip(env * 1.6, 0, 1))
    # soft card edges: nothing reaches the strip's sides at full strength
    alpha *= (L.smoothstep(0.0, 0.1, u) * L.smoothstep(1.0, 0.9, u))[None, :]
    col = np.where(acc > 1e-4, rgb / np.maximum(acc, 1e-4), 0.98)  # RGB everywhere (no dark fringes under filtering)
    col = L.box_blur(col, 1)
    out = np.empty((h, size, 4), np.float32)
    out[..., 0] = out[..., 1] = out[..., 2] = np.clip(col, 0, 1)
    out[..., 3] = np.clip(alpha, 0, 1)
    return out


# ------------------------------------------------------------------------------------------------
# roots
# ------------------------------------------------------------------------------------------------
def region_lift(wmap, names):
    def w(bones):
        return sum(wmap.get(b, 0.0) for b in bones)
    if w(L.TAIL) > 0.5:
        return "tail"
    if w(["Neck", "Chest"]) > 0.5:
        return "ruff"
    if w(["Pelvis", "Thigh_L", "Thigh_R"]) > 0.5:
        return "britches"
    if w(["Head", "Jaw"]) > 0.5:
        return "head"
    if w(["UpperArm_L", "UpperArm_R", "Shin_L", "Shin_R"]) > 0.5:
        return "leg"
    return "body"


def flow_dir(wmap, bones, P, n):
    """Direction the fur lies, in the tangent plane: along the spine toward the tail, down the limbs, out the tail."""
    g = np.zeros(3)
    for b, w in wmap.items():
        if w <= 0:
            continue
        bone = bones[b]
        d = np.array(bone.tail_local - bone.head_local)
        d /= np.linalg.norm(d) + 1e-9
        if b in ("Pelvis", "Spine_01", "Spine_02", "Chest", "Root"):
            d = np.array([0.0, -1.0, -0.15])          # toward the tail
        elif b in ("Neck", "Head", "Jaw"):
            d = np.array([0.0, -0.8, -0.6])           # back and down: the ruff
        elif b in ("Scapula_L", "Scapula_R"):
            d = np.array([0.0, -0.5, -0.85])
        g += w * d
    # gravity on the flanks, belly and tail sides
    side = abs(n[0]) + max(0.0, -n[2])
    g = g + np.array([0.0, 0.0, -0.55 * side])
    f = g - np.dot(g, n) * n
    ln = np.linalg.norm(f)
    if ln < 1e-6:
        f = np.cross(n, [1.0, 0.0, 0.0])
        ln = np.linalg.norm(f)
    return f / ln


def sample_roots(ob, W, names, rng, density):
    me = ob.data
    me.calc_loop_triangles()
    tris = me.loop_triangles
    nt = len(tris)
    tv = np.empty(nt * 3, np.int32)
    tris.foreach_get("vertices", tv)
    tv = tv.reshape(nt, 3)
    tl = np.empty(nt * 3, np.int32)
    tris.foreach_get("loops", tl)
    tl = tl.reshape(nt, 3)
    tm = np.empty(nt, np.int32)
    tris.foreach_get("material_index", tm)
    co = L.get_co(ob)
    vn = np.empty(len(me.vertices) * 3, np.float32)
    me.vertices.foreach_get("normal", vn)
    vn = vn.reshape(-1, 3)
    uv = np.empty(len(me.loops) * 2, np.float32)
    me.uv_layers.active.data.foreach_get("uv", uv)
    uv = uv.reshape(-1, 2)
    flen = np.array([FUR_LEN.get(nm, 0.0) for nm in names])
    vlen = W @ flen                                   # per-vertex fur length
    keep = tm == 0
    a, b, c = co[tv[:, 0]], co[tv[:, 1]], co[tv[:, 2]]
    area = 0.5 * np.linalg.norm(np.cross(b - a, c - a), axis=1)
    tlen = vlen[tv].mean(1)
    # face: short fur only behind the eyes / on the cheeks; nothing on the muzzle, eyes or the face's front
    hw = L.wsum(W, names, ["Head", "Jaw"])[tv].mean(1)
    cen = (a + b + c) / 3
    front = (cen[:, 1] > 0.165) & (np.abs(cen[:, 0]) < 0.026) & (hw > 0.3)
    paws = L.wsum(W, names, L.PAWS + ["Hock_L", "Hock_R", "Forearm_L", "Forearm_R"])[tv].mean(1) > 0.4
    ears = L.wsum(W, names, L.EARS)[tv].mean(1) > 0.2
    keep &= ~front & ~paws & ~ears & (tlen >= MIN_LEN)
    # cards per area: coverage ~2.6 layers of strips (L x w), more on the tail plume
    wcard = CARD_W0 + CARD_WK * tlen
    tailw = L.wsum(W, names, L.TAIL)[tv].mean(1)
    dens = COVER / np.maximum(tlen * wcard, 1e-6) * (1 + 2.5 * tailw) * density
    expect = np.where(keep, area * dens, 0.0)
    cnt = rng.poisson(expect)
    idx = np.repeat(np.arange(nt), cnt)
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


# ------------------------------------------------------------------------------------------------
# cards
# ------------------------------------------------------------------------------------------------
def build_cards(arm, P, N, WR, LEN, names, rng, bvh=None):
    bones = arm.data.bones
    from mathutils import Vector
    skipped = 0
    verts, faces, uvs, rootn, rows, card_of = [], [], [], [], [], []
    for i in range(len(P)):
        n = N[i]
        wmap = {names[k]: float(WR[i, k]) for k in np.nonzero(WR[i] > 0.02)[0]}
        reg = region_lift(wmap, names)
        f = flow_dir(wmap, bones, P[i], n)
        # jitter the flow around the normal
        ang = rng.normal(0, 0.30 if reg != "tail" else 0.45)
        b0 = np.cross(n, f)
        f = f * math.cos(ang) + b0 * math.sin(ang)
        ln = LEN[i] * rng.uniform(0.75, 1.2)
        lift = math.radians(LIFT[reg] + rng.uniform(-10, 10))
        droop = math.radians(rng.uniform(25, 45) if reg != "tail" else rng.uniform(10, 30))
        fin = rng.random() < 0.3
        if fin:
            lift *= 0.55  # edge-on cards hug the coat, or they read as spikes
        # spine of the card: per segment the elevation goes from `lift` down to `lift - droop` (plus gravity)
        pts = [P[i] - n * 0.0025]
        for s in range(SEGS):
            t = (s + 0.5) / SEGS
            el = lift - droop * t
            d = f * math.cos(el) + n * math.sin(el)
            d = d + np.array([0.0, 0.0, -0.25 * t]) * (ln / 0.03)
            d /= np.linalg.norm(d)
            pts.append(pts[-1] + d * ln / SEGS)
        pts = np.array(pts)
        if bvh is not None and blocked(bvh, pts, n, ln):
            skipped += 1
            continue
        width = (CARD_W0 + CARD_WK * LEN[i]) * rng.uniform(0.8, 1.2)
        col = rng.integers(0, COLS)
        flip = rng.random() < 0.5
        base = len(verts)
        for s, p in enumerate(pts):
            t = s / SEGS
            tan = pts[min(s + 1, SEGS)] - pts[max(s - 1, 0)]
            tan /= np.linalg.norm(tan) + 1e-9
            side = np.cross(tan, n) if not fin else n - np.dot(n, tan) * tan
            side /= np.linalg.norm(side) + 1e-9
            hw = 0.5 * width * (1.0 - 0.25 * t)
            for k, sgn in enumerate((-1.0, 1.0)):
                verts.append(p + side * sgn * hw)
                u = (col + (k if not flip else 1 - k)) / COLS
                uvs.append((u, t))
                rootn.append(n)
                rows.append(t)
                card_of.append(i)
        for s in range(SEGS):
            a0 = base + 2 * s
            faces.append((a0, a0 + 1, a0 + 3, a0 + 2))
    print("[fur] skipped %d cards that would grow into the body (crevices)" % skipped)
    return (np.array(verts), faces, np.array(uvs), np.array(rootn), np.array(rows), np.array(card_of))


def body_bvh(ob):
    """BVH of everything but the cards (coat, eyes, whiskers excluded too: only material 0)."""
    from mathutils.bvhtree import BVHTree
    me = ob.data
    me.calc_loop_triangles()
    tv = [t.vertices[:] for t in me.loop_triangles if t.material_index == 0]
    co = L.get_co(ob)
    return BVHTree.FromPolygons([tuple(map(float, c)) for c in co], tv)


def blocked(bvh, pts, n, ln):
    """True when the card's path (or the space just above its root) runs into another part of the body."""
    from mathutils import Vector
    o = pts[0] + n * 0.004
    hit = bvh.ray_cast(Vector(o), Vector(n), 0.8 * ln)
    if hit[0] is not None:
        return True
    for a, b in zip(pts[1:-1], pts[2:]):
        d = b - a
        dl = float(np.linalg.norm(d))
        hit = bvh.ray_cast(Vector(a), Vector(d / dl), dl)
        if hit[0] is not None:
            return True
    return False


def coat_uv_under(ob, pts):
    """UV and shading normal of the nearest coat point under each position, so a card shows the colour it lies
    over and lights like the coat right under it (no card outlines from shading jumps)."""
    from mathutils import Vector
    from mathutils.bvhtree import BVHTree
    me = ob.data
    me.calc_loop_triangles()
    tris = [t for t in me.loop_triangles if t.material_index == 0]
    co = L.get_co(ob)
    uv = np.empty(len(me.loops) * 2, np.float32)
    me.uv_layers.active.data.foreach_get("uv", uv)
    uv = uv.reshape(-1, 2)
    tv = np.array([t.vertices[:] for t in tris])
    tl = np.array([t.loops[:] for t in tris])
    cn = np.empty(len(me.loops) * 3, np.float32)
    me.corner_normals.foreach_get("vector", cn)
    cn = cn.reshape(-1, 3)
    bvh = BVHTree.FromPolygons([tuple(map(float, c)) for c in co], tv.tolist())
    out = np.empty((len(pts), 2), np.float32)
    nrm = np.empty((len(pts), 3), np.float32)
    for i, p in enumerate(pts):
        loc, _, fi, _ = bvh.find_nearest(Vector(p))
        a, b, c = co[tv[fi]]
        q = np.array(loc)
        v0, v1, v2 = b - a, c - a, q - a
        d00, d01, d11 = v0 @ v0, v0 @ v1, v1 @ v1
        d20, d21 = v2 @ v0, v2 @ v1
        den = d00 * d11 - d01 * d01 + 1e-20
        bb = (d11 * d20 - d01 * d21) / den
        cc = (d00 * d21 - d01 * d20) / den
        w = np.clip([1 - bb - cc, bb, cc], 0, 1)
        w /= w.sum()
        out[i] = w @ uv[tl[fi]]
        nv = w @ cn[tl[fi]]
        nrm[i] = nv / (np.linalg.norm(nv) + 1e-9)
    return out, nrm


def sample_albedo(img, UV):
    A = L.image_array(img)                      # (h, w, 4), Blender pixel space: row 0 = v 0
    # the local coat colour, not one texel: half a fine blur, half a wide one (stripes soft on long fur)
    A = 0.5 * L.box_blur(A, max(2, img.size[0] // 256)) + 0.5 * L.box_blur(A, max(4, img.size[0] // 64))
    h, w = A.shape[:2]
    x = np.clip(UV[:, 0] * w - 0.5, 0, w - 1.001)
    y = np.clip(UV[:, 1] * h - 0.5, 0, h - 1.001)
    x0, y0 = np.floor(x).astype(int), np.floor(y).astype(int)
    fx, fy = (x - x0)[:, None], (y - y0)[:, None]
    c = (A[y0, x0, :3] * (1 - fx) * (1 - fy) + A[y0, x0 + 1, :3] * fx * (1 - fy) +
         A[y0 + 1, x0, :3] * (1 - fx) * fy + A[y0 + 1, x0 + 1, :3] * fx * fy)
    return L.srgb_to_lin(np.clip(c, 0, 1)) if not img.is_float else c


def coat_image(me):
    m = me.materials[0]
    for n in m.node_tree.nodes:
        if n.type == "TEX_IMAGE" and any(l.to_socket.name == "Base Color" for o in n.outputs for l in o.links):
            return n.image
    return next(n.image for n in m.node_tree.nodes if n.type == "TEX_IMAGE")


def card_image(me):
    return next(n.image for n in me.materials[CARD_MAT].node_tree.nodes if n.type == "TEX_IMAGE")


def wire_vertex_colour(mat):
    """Base Color = card atlas x Color Attribute (glTF COLOR_0 multiplies the base colour)."""
    nt = mat.node_tree
    bsdf = next(n for n in nt.nodes if n.type == "BSDF_PRINCIPLED")
    tex = next(n for n in nt.nodes if n.type == "TEX_IMAGE")
    for n in [n for n in nt.nodes if n.type in ("VERTEX_COLOR", "MIX", "MATH")]:  # a re-run on our own output
        nt.nodes.remove(n)
    nt.links.new(tex.outputs["Alpha"], bsdf.inputs["Alpha"])
    for l in list(bsdf.inputs["Base Color"].links):
        nt.links.remove(l)
    va = nt.nodes.new("ShaderNodeVertexColor")
    va.layer_name = "Color"
    mix = nt.nodes.new("ShaderNodeMix")
    mix.data_type = "RGBA"
    mix.blend_type = "MULTIPLY"
    mix.inputs["Factor"].default_value = 1.0
    nt.links.new(tex.outputs["Color"], mix.inputs[6])
    nt.links.new(va.outputs["Color"], mix.inputs[7])
    nt.links.new(mix.outputs[2], bsdf.inputs["Base Color"])


def main():
    (src, dst), opts = args()
    if os.path.normcase(os.path.abspath(dst)).startswith(os.path.normcase(os.path.abspath(os.path.join("Models", "House")))):
        raise SystemExit("refusing to write into Models/House")
    rng = np.random.default_rng(int(opts["seed"]))
    arm, ob = L.load_cat(src)
    me = ob.data
    W, names = L.vertex_weights(ob)
    P, N, UV, WR, LEN = sample_roots(ob, W, names, rng, opts["density"])
    print("[fur] roots", len(P))

    # keep the body's corner normals (custom, from the glTF) by original face index
    nloops = len(me.loops)
    cn = np.empty(nloops * 3, np.float32)
    me.corner_normals.foreach_get("vector", cn)
    cn = cn.reshape(-1, 3)
    ls = np.empty(len(me.polygons), np.int32)
    me.polygons.foreach_get("loop_start", ls)

    verts, faces, uvs, rootn, rows, card_of = build_cards(arm, P, N, WR, LEN, names, rng, body_bvh(ob))
    kept = np.unique(card_of)
    print("[fur] cards", len(kept), "verts", len(verts), "faces", len(faces))
    under_uv, under_n = coat_uv_under(ob, verts)
    under_col = sample_albedo(coat_image(me), under_uv)
    rootn = under_n

    bm = bmesh.new()
    bm.from_mesh(me)
    forig = bm.faces.layers.int.new("forig")
    for f in bm.faces:
        f[forig] = f.index
    old = [v for v in bm.verts if v.link_faces and all(f.material_index == CARD_MAT for f in v.link_faces)]
    bmesh.ops.delete(bm, geom=old, context="VERTS")
    nbody = len(bm.verts)
    uvl = bm.loops.layers.uv.active
    bv = [bm.verts.new(p) for p in verts]
    bm.verts.index_update()
    for fc in faces:
        f = bm.faces.new([bv[k] for k in fc])
        f.material_index = CARD_MAT
        f.smooth = True
        f[forig] = -1
        for lp in f.loops:
            lp[uvl].uv = uvs[lp.vert.index - nbody]
    bm.to_mesh(me)
    bm.free()
    me.update()

    # skin weights: the root's blended weights (top 4, normalised) on every card vertex
    top = np.argsort(-WR, axis=1)[:, :4]
    for j, ci in enumerate(kept):
        wsel = WR[ci, top[ci]]
        wsel = wsel / max(wsel.sum(), 1e-9)
        vids = list(range(nbody + j * (SEGS + 1) * 2, nbody + (j + 1) * (SEGS + 1) * 2))
        for k, gi in enumerate(top[ci]):
            if wsel[k] > 1e-4:
                ob.vertex_groups[names[gi]].add(vids, float(wsel[k]), "REPLACE")

    # vertex colour: white on the coat, root colour on the cards (darker root, paler tip)
    nv = len(me.vertices)
    col = np.ones((nv, 4), np.float32)
    # long hair reads lighter than the coat's stripes (the photos' plume is light apricot with soft bands): blend
    # toward the coat's own cream, most on the tail where the rings would otherwise turn the plume rust
    tailw = L.wsum(WR, names, L.TAIL)[card_of][:, None]
    cream = L.srgb_to_lin(np.array(CREAM) / 255.0)
    rc = under_col + (cream - under_col) * (LIGHTEN + LIGHTEN_TAIL * tailw)
    shade = (0.93 + 0.10 * rows)[:, None]
    pale = L.smoothstep(0.5, 1.0, rows)[:, None] * 0.10
    col[nbody:, :3] = np.clip(rc * shade + pale * (1 - rc), 0, 1)
    for a in list(me.color_attributes):  # a re-run on our own output (the importer names COLOR_0 "Color")
        me.color_attributes.remove(a)
    attr = me.color_attributes.new("Color", "FLOAT_COLOR", "POINT")
    attr.data.foreach_set("color", col.ravel())
    me.color_attributes.active_color = attr

    # custom normals: body corners as imported, card corners = the root's coat normal
    fo = np.empty(len(me.polygons), np.int32)
    me.attributes["forig"].data.foreach_get("value", fo)
    nls = np.empty(len(me.polygons), np.int32)
    me.polygons.foreach_get("loop_start", nls)
    ntot = np.empty(len(me.polygons), np.int32)
    me.polygons.foreach_get("loop_total", ntot)
    lv = np.empty(len(me.loops), np.int32)
    me.loops.foreach_get("vertex_index", lv)
    out = np.zeros((len(me.loops), 3), np.float32)
    for pi in range(len(me.polygons)):
        s, t = nls[pi], ntot[pi]
        if fo[pi] >= 0:
            out[s:s + t] = cn[ls[fo[pi]]:ls[fo[pi]] + t]
        else:
            out[s:s + t] = rootn[lv[s:s + t] - nbody]
    me.attributes.remove(me.attributes["forig"])
    me.normals_split_custom_set(out.tolist())

    # strand atlas into the existing card image; material: atlas x vertex colour
    img = card_image(me)
    if img.size[0] != ATLAS or img.size[1] != ATLAS:
        img.scale(ATLAS, ATLAS)
    set_atlas = strand_atlas(rng)
    L.set_image_array(img, set_atlas)
    wire_vertex_colour(me.materials[CARD_MAT])

    L.export_cat(dst)
    print("[fur] wrote", dst)


if __name__ == "__main__":
    main()
