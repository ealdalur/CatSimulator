"""Ear length: shortens or lengthens a cat's ears to a target length, measured in interocular distances (IOD).

    blender -b --python tools/cats/ears.py -- <in.glb> <out.glb> [--length 1.3] [--width 1.0] [--dry]

The ears are the vertices skinned to the ear bones (catlib.EARS). Per ear:
  * base = the mean of the ear/head border vertices (ear weight 0.25..0.75), tip = the ear vertex farthest from the
    ear bone's head, length = |tip - base| / IOD (the distance between the two eyes' centres, front view x, z; the eyes
    are the clear-coat material);
  * every vertex moves toward the base along the base -> tip axis by length scale = target / current (across the ear
    by --width), blended by its ear weight, so the ear's root stays put and the head is untouched; the custom
    normals take the matching inverse-transpose.
A target, not a factor: re-running on its own output changes nothing. Measured on the reference photos
(Models/Cats/cat_references/oreo2.jpg, face-on): Oreo's ears are ~1.3 IOD long (base middle to tip).
"""
import os
import sys

import bpy
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import catlib as L  # noqa: E402


def args():
    a = sys.argv[sys.argv.index("--") + 1:]
    pos = [x for x in a if not x.startswith("--")]
    opts = {"length": 1.3, "width": 1.0, "dry": False}
    i = 0
    while i < len(a):
        if a[i] == "--dry":
            opts["dry"] = True
        elif a[i] in ("--length", "--width"):
            opts[a[i][2:]] = float(a[i + 1])
            pos.remove(a[i + 1])
            i += 1
        i += 1
    if len(pos) != 2:
        raise SystemExit(__doc__)
    return pos, opts


def eye_slots(me):
    return [i for i, m in enumerate(me.materials) if m is not None and m.use_nodes and any(
        n.type == "BSDF_PRINCIPLED" and n.inputs["Coat Weight"].default_value > 0 for n in m.node_tree.nodes)]


def main():
    (src, dst), opts = args()
    house = os.path.normcase(os.path.abspath(os.path.join("Models", "House")))
    if os.path.normcase(os.path.abspath(dst)).startswith(house):
        raise SystemExit("refusing to write into Models/House")
    arm, ob = L.load_cat(src)
    me = ob.data
    W, names = L.vertex_weights(ob)
    co = L.get_co(ob).astype(np.float64)
    em = np.zeros(len(co), bool)
    for i in eye_slots(me):
        em |= L.material_vertex_mask(ob, i)
    if not em.any():
        raise SystemExit("no eye material (clear coat) found")
    eL, eR = co[em & (co[:, 0] > 0)].mean(0), co[em & (co[:, 0] < 0)].mean(0)
    iod = np.linalg.norm((eL - eR)[[0, 2]])
    loop_v = np.empty(len(me.loops), np.int64)
    me.loops.foreach_get("vertex_index", loop_v)
    loop_n = np.array([c.vector[:] for c in me.corner_normals]) if me.has_custom_normals else \
        np.array([lp.normal[:] for lp in me.loops])
    new, new_n = co.copy(), loop_n.copy()
    for e in L.EARS:
        if e not in names:
            raise SystemExit("no %s vertex group" % e)
        w = W[:, names.index(e)].astype(np.float64)
        ear = w > 0.5
        border = (w > 0.25) & (w < 0.75)
        h = np.array(arm.data.bones[e].head_local)
        tip = co[ear][np.linalg.norm(co[ear] - h, axis=1).argmax()]
        base = co[border].mean(0)
        u = (tip - base) / np.linalg.norm(tip - base)
        cur = np.linalg.norm(tip - base) / iod
        sl, sw = opts["length"] / cur, opts["width"]
        print("[ears] %s: length %.2f IOD -> %.2f (x%.3f), width x%.3f" % (e, cur, opts["length"], sl, sw))
        M = sl * np.outer(u, u) + sw * (np.eye(3) - np.outer(u, u))
        Minv = np.outer(u, u) / sl + (np.eye(3) - np.outer(u, u)) / sw
        m = w > 0
        rel = co[m] - base
        new[m] += w[m, None] * (rel @ M.T - rel)
        lm = m[loop_v]
        wl = w[loop_v][lm, None]
        n = loop_n[lm]
        n2 = n @ Minv.T
        n2 /= np.linalg.norm(n2, axis=1, keepdims=True)
        n3 = n * (1 - wl) + n2 * wl
        new_n[lm] = n3 / np.linalg.norm(n3, axis=1, keepdims=True)
    print("[ears] IOD %.1f mm, moved %d vertices, largest move %.1f mm" % (
        iod * 1000, int((np.linalg.norm(new - co, axis=1) > 1e-6).sum()), np.linalg.norm(new - co, axis=1).max() * 1000))
    if opts["dry"]:
        return
    L.set_co(ob, new)
    me.normals_split_custom_set([tuple(v) for v in new_n])
    L.export_cat(dst)
    print("[ears] wrote", dst)


main()
