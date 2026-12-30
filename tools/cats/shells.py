"""Shell fur: stacked offset layers of a cat's coat, for the real-time renderer (the "shells" of games' fur).

    blender -b --python tools/cats/shells.py -- <in.glb> <out.glb> [--layers N] [--strip 1]

Re-runnable on its own output (in.glb = out.glb is fine): shells already on the input are taken off first, so the cat
gets its body back (layer 0 returns to the coat material) before new ones are grown. --strip 1 writes the body only.

Adds a skinned copy of the furred coat per layer to the cat mesh, in one new material (glTF extras cat_fur = "shell")
that the editor routes to the CatFurShell master. The strand groom (groom.py) is the baseline: every coat vertex
grows the path its hair would take there (per-bone length, lift off the skin, lie along the flow, droop, pushed out of
the body, cut short of the eye openings); layer i of N sits at fraction (i + 1) / N along that path, so the shells are
combed the way the fur lies. The hair pattern itself is drawn in the material from the hair's root:
  UV0 = the coat UV (colour), UV1 = root position x, y and UV2 = root z, layer height h (0..1], UV3 = height off the skin
  (m), the root being the rest-pose skin point under the shell (Blender mesh space, m) - the pattern keeps one size
  everywhere, lines up across the layers and moves with the skin.
The furred faces are groom.fur_faces (no fur on the eyes, nose leather, inner ears, paw pads). Models/House is never
written.
"""
import math
import os
import sys

import bmesh
import bpy
import numpy as np
from mathutils import Vector
from mathutils.bvhtree import BVHTree  # noqa: F401  (groom.body_bvh)
from mathutils.kdtree import KDTree

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import catlib as L  # noqa: E402
import furcards as FC  # noqa: E402
import groom as G  # noqa: E402

STEPS = 8   # segments along each vertex's hair path
# shell height vs the groom's hair length, per region: layers this far apart on the 4 cm tail plume read as steps
LEN_SCALE = {"tail": 0.8}
MUZZLE_LEN = 0.35   # the muzzle's fur, x the head's: short, so the white muzzle reads furry but keeps its shape


def args():
    a = sys.argv[sys.argv.index("--") + 1:]
    pos, opts, i = [], {"layers": 24}, 0
    while i < len(a):
        if a[i].startswith("--"):
            opts[a[i][2:]] = float(a[i + 1])
            i += 2
        else:
            pos.append(a[i])
            i += 1
    return pos, opts


def sm_loop_v(me):
    v = np.empty(len(me.loops), np.int64)
    me.loops.foreach_get("vertex_index", v)
    return v


def strip_shells(ob):
    """Takes shell fur this script added off the mesh: deletes the layers (cat_fur = "shell"), moves layer 0
    (cat_fur = "base") back to the coat material, drops both materials and the fur UV maps. Returns True if any."""
    me = ob.data
    tag = [m.get("cat_fur") if m is not None else None for m in me.materials]
    if not any(t in ("shell", "base") for t in tag):
        return False
    coat = min(G.mat_roles(me)[0])
    mi = np.empty(len(me.polygons), np.int32)
    me.polygons.foreach_get("material_index", mi)
    for i, t in enumerate(tag):
        if t == "base":
            mi[mi == i] = coat
    me.polygons.foreach_set("material_index", mi)
    # the export split the body's vertices wherever the fur UVs differ (glTF: one value per vertex): weld the copies
    # that agree on position, coat UV and normal again - exactly the splits the fur UVs added
    lv = np.empty(len(me.loops), np.int64)
    me.loops.foreach_get("vertex_index", lv)
    cn = np.array([c.vector[:] for c in me.corner_normals])
    uv0 = np.empty(len(me.loops) * 2)
    me.uv_layers[0].data.foreach_get("uv", uv0)
    first = np.full(len(me.vertices), -1, np.int64)
    first[lv[::-1]] = np.arange(len(lv))[::-1]
    co = L.get_co(ob)
    uvv, nv = uv0.reshape(-1, 2)[first], cn[first]
    lshell = np.repeat(np.isin(mi, [i for i, t in enumerate(tag) if t == "shell"]),
                       np.diff(np.append([p.loop_start for p in me.polygons], len(me.loops))))
    body = np.zeros(len(co), bool)
    body[lv[~lshell]] = True
    kd = KDTree(len(co))
    for i, p in enumerate(co):
        kd.insert(Vector(p), i)
    kd.balance()
    target = np.arange(len(co))
    for i in np.flatnonzero(body):
        if target[i] != i:
            continue
        for _, j, _ in kd.find_range(Vector(co[i]), 1e-6):
            if j > i and body[j] and target[j] == j and np.abs(uvv[j] - uvv[i]).max() < 1e-5 and nv[j] @ nv[i] > 0.99996:
                target[j] = i
    bm = bmesh.new()
    bm.from_mesh(me)
    bm.verts.ensure_lookup_table()
    shell = {i for i, t in enumerate(tag) if t == "shell"}
    ltot = np.empty(len(me.polygons), np.int64)
    me.polygons.foreach_get("loop_total", ltot)
    keep_loops = np.repeat(~np.isin(mi, list(shell)), ltot)
    tmap = {bm.verts[v]: bm.verts[t] for v, t in enumerate(target) if t != v}
    bmesh.ops.weld_verts(bm, targetmap=tmap)
    bmesh.ops.delete(bm, geom=[f for f in bm.faces if f.material_index in shell], context="FACES")
    bm.to_mesh(me)
    bm.free()
    # custom normals are stored relative to each corner's automatic normal, which the weld changes: set the
    # absolute ones again (the kept faces keep their order and corner order)
    me.normals_split_custom_set([tuple(v) for v in cn[keep_loops]])
    for i in sorted((i for i, t in enumerate(tag) if t in ("shell", "base")), reverse=True):
        m = me.materials.pop(index=i)   # shifts the higher polygon material indices down
        if m is not None and m.users == 0:
            bpy.data.materials.remove(m)   # frees its name for the new layers' material
    # the fur UV maps: this script's names, or after a glTF round trip (no names kept) every map after the coat's
    while len(me.uv_layers) > 1:
        me.uv_layers.remove(me.uv_layers[-1])
    me.update()
    print("[shells] took the old shells off: %d vertices, %d polygons left" % (len(me.vertices), len(me.polygons)))
    return True


def hair_paths(arm, P, N, WR, LEN, names):
    """groom.grow without the per-hair randomness: the mean lie of the fur at each vertex."""
    bones = arm.data.bones
    n = len(P)
    pts = np.zeros((n, STEPS + 1, 3))
    for i in range(n):
        wmap = {names[j]: float(WR[i, j]) for j in np.nonzero(WR[i] > 0.02)[0]}
        r = G.region(wmap)
        nn = N[i]
        f = G.tail_dir(wmap, bones, nn) if r == "tail" else FC.flow_dir(wmap, bones, P[i], nn)
        sag = G.SAG.get(r, 0.20)
        ln = LEN[i] * LEN_SCALE.get(r, 1.0)
        lift, droop = math.radians(G.LIFT[r]), math.radians(G.DROOP[r])
        p = P[i].copy()
        pts[i, 0] = p
        for s in range(STEPS):
            t = (s + 0.5) / STEPS
            el = lift - droop * t
            d = f * math.cos(el) + nn * math.sin(el)
            d = d + np.array([0.0, 0.0, -sag * t]) * (ln / 0.03)
            d /= np.linalg.norm(d)
            p = p + d * ln / STEPS
            pts[i, s + 1] = p
    return pts


def at(pts, K, h):
    """Point at fraction h along each path; a path cut short (eye openings) is spread over all the layers - shorter
    fur there, not upper layers collapsed into a wall at the cut."""
    x = h * np.maximum(K, 1).astype(float)
    s0 = np.minimum(np.floor(x).astype(int), STEPS - 1)
    f = (x - s0)[:, None]
    idx = np.arange(len(pts))
    return pts[idx, s0] * (1 - f) + pts[idx, s0 + 1] * f


def main():
    (src, dst), opts = args()
    house = os.path.normcase(os.path.abspath(os.path.join("Models", "House")))
    if os.path.normcase(os.path.abspath(dst)).startswith(house):
        raise SystemExit("refusing to write into Models/House")
    nl = int(opts["layers"])
    arm, ob = L.load_cat(src)
    strip_shells(ob)
    me = ob.data
    if opts.get("strip"):
        L.export_cat(dst)
        print("[shells] wrote the body only:", dst)
        return
    W, names = L.vertex_weights(ob)
    # the muzzle is furred too (short, MUZZLE_LEN), all but the nose leather
    tv, tl, uv, vn, co, vlen, area, keep = G.fur_faces(ob, W, names, muzzle=False)
    vlen = vlen * (1 - (1 - MUZZLE_LEN) * G.muzzle_weight(co, W, names))
    ftv, ftl = tv[keep], tl[keep]
    vids = np.unique(ftv.ravel())
    remap = np.full(len(co), -1, np.int64)
    remap[vids] = np.arange(len(vids))
    print("[shells] furred triangles %d, vertices %d, layers %d" % (len(ftv), len(vids), nl))
    # vertex normals (smooth, the skin's own): average of the corner normals the mesh shades with
    cn = np.array([c.vector[:] for c in me.corner_normals]) if me.has_custom_normals else None
    vnorm = np.zeros((len(co), 3))
    if cn is not None:
        lv = np.array([lp.vertex_index for lp in me.loops])
        np.add.at(vnorm, lv, cn)
    else:
        vnorm[:] = vn
    vnorm /= np.linalg.norm(vnorm, axis=1, keepdims=True) + 1e-12
    P, Nn, WR, LEN = co[vids], vnorm[vids], W[vids], vlen[vids]
    pts = hair_paths(arm, P, Nn, WR, LEN, names)
    K = np.full(len(vids), STEPS)
    bvh = G.body_bvh(ob)
    pts = G.collide(bvh, pts, K)
    pts, K = G.eye_clear(ob, bvh, pts, K)
    # --- the shell mesh: nl copies of the furred triangles
    nv = len(vids)
    hs = [(i + 1) / nl for i in range(nl)]
    verts = np.concatenate([at(pts, K, h) for h in hs])
    faces = np.concatenate([remap[ftv] + i * nv for i in range(nl)])
    sm = bpy.data.meshes.new("FurShells")
    sm.from_pydata(verts.tolist(), [], faces.tolist())
    sm.shade_smooth()   # flat faces decode the custom normals per corner: no vertex sharing on export
    sm.update()
    nloops = len(sm.loops)
    if nloops != len(faces) * 3:
        raise SystemExit("unexpected loop count")
    # loops follow the face corners in order: corner c of layer copy i of furred triangle t
    corner_vid = np.tile(ftv.ravel(), nl)                     # source vertex of each new loop
    corner_loop = np.tile(ftl.ravel(), nl)                    # source loop (coat UV)
    corner_h = np.repeat(np.array(hs), len(ftv) * 3)
    lay = [sm.uv_layers.new(name=n) for n in ("UVMap", "FurRootXY", "FurRootZH", "FurHeight")]
    lay[0].data.foreach_set("uv", uv[corner_loop].ravel())
    root = co[corner_vid]
    lay[1].data.foreach_set("uv", root[:, :2].ravel())
    lay[2].data.foreach_set("uv", np.stack([root[:, 2], corner_h], 1).ravel())
    # UV3 = the layer's height off the skin along the skin normal (m): the material's depth push (Lumen's AO)
    lift = np.einsum("ij,ij->i", verts[sm_loop_v(sm)] - root, vnorm[corner_vid])
    lay[3].data.foreach_set("uv", np.stack([np.maximum(lift, 0.0), np.zeros(nloops)], 1).ravel())
    sm.normals_split_custom_set([tuple(v) for v in vnorm[corner_vid]])
    # material: the coat's colour texture, tagged for the importer
    coat_img = FC.coat_image(me)
    mat = bpy.data.materials.new("Mat_FurShell_" + os.path.splitext(os.path.basename(dst))[0])
    mat.use_nodes = True
    nt = mat.node_tree
    bsdf = next(n for n in nt.nodes if n.type == "BSDF_PRINCIPLED")
    tex = nt.nodes.new("ShaderNodeTexImage")
    tex.image = coat_img
    nt.links.new(tex.outputs["Color"], bsdf.inputs["Base Color"])
    bsdf.inputs["Roughness"].default_value = 0.8
    bsdf.inputs["Specular IOR Level"].default_value = 0.3   # exported as KHR_materials_specular 0.6 = UE Specular 0.3
    mat["cat_fur"] = "shell"
    mat["cat_fur_layers"] = nl
    sm.materials.append(mat)
    so = bpy.data.objects.new("FurShells", sm)
    bpy.context.scene.collection.objects.link(so)
    so.matrix_world = ob.matrix_world.copy()
    # skin weights: the source vertex's, layer by layer
    bm = bmesh.new()
    bm.from_mesh(sm)
    dl = bm.verts.layers.deform.verify()
    groups = [[(g.group, g.weight) for g in me.vertices[int(v)].groups] for v in vids]
    for g in ob.vertex_groups:
        so.vertex_groups.new(name=g.name)
    bm.verts.ensure_lookup_table()
    for i, bv in enumerate(bm.verts):
        d = bv[dl]
        for gi, w in groups[i % nv]:
            d[gi] = w
    bm.to_mesh(sm)
    bm.free()
    sm.normals_split_custom_set([tuple(v) for v in vnorm[corner_vid]])
    # the cat's mesh gets the extra UV maps before the join so every primitive exports the same set: its own position
    # as the root, layer height 0 and height off the skin 0
    lv = np.empty(len(me.loops), np.int32)
    me.loops.foreach_get("vertex_index", lv)
    own = {"FurRootXY": co[lv, :2], "FurRootZH": np.stack([co[lv, 2], np.zeros(len(lv))], 1),
           "FurHeight": np.zeros((len(lv), 2))}
    for n in ("FurRootXY", "FurRootZH", "FurHeight"):
        if n not in me.uv_layers:
            me.uv_layers.new(name=n, do_init=False)
        me.uv_layers[n].data.foreach_set("uv", own[n].ravel())
    # layer 0: the furred coat polygons themselves move to a second fur slot (cat_fur = "base", the same master,
    # drawn solid, casting shadows and seen by ray tracing), so the gaps between the clumps show the fur's root colour;
    # with the short-cropped coat around the eyes (no shells there), which in the plain coat's colour read as pale rings
    base = G.fur_faces(ob, W, names, eyes=False, muzzle=False)[7]
    tp = np.empty(len(me.loop_triangles), np.int32)
    me.loop_triangles.foreach_get("polygon_index", tp)
    base_poly = np.zeros(len(me.polygons), bool)
    base_poly[tp[base]] = True
    base_poly[tp[~base]] = False
    bmat = mat.copy()
    bmat.name = "Mat_FurBase_" + os.path.splitext(os.path.basename(dst))[0]
    bmat["cat_fur"] = "base"
    me.materials.append(bmat)
    mi = np.empty(len(me.polygons), np.int32)
    me.polygons.foreach_get("material_index", mi)
    mi[base_poly] = len(me.materials) - 1
    me.polygons.foreach_set("material_index", mi)
    me.update()
    print("[shells] base layer: %d of %d polygons" % (base_poly.sum(), len(me.polygons)))
    bpy.ops.object.select_all(action="DESELECT")
    so.select_set(True)
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob
    bpy.ops.object.join()
    me = ob.data
    print("[shells] mesh now %d vertices, %d triangles, uv maps %s" % (len(me.vertices), sum(len(p.vertices) - 2 for p in me.polygons), [u.name for u in me.uv_layers]))
    L.export_cat(dst)
    print("[shells] wrote", dst)


if __name__ == "__main__":
    main()
