"""Aim a cat's eyeballs: turn each eye in its socket so the painted pupil looks out through the middle of the lids.

    blender -b --python tools/cats/aim_eyes.py -- <in.glb> <out.glb> [--amount F] [--dry]

Data-driven, per eye (left / right by the side of the head):
  * eye = the faces of the eye material (the clear-coat one), fitted with a sphere (centre, radius);
  * pupil direction = from the centre to the dark texels (eye texture luminance < 0.04) on the eye's visible cap;
  * opening direction = from the centre to the non-eye vertices that ring the eye (the lid rim);
  * the eye's vertices (and their custom normals) turn about the centre by the rotation pupil -> opening (x amount).
Models/House is never written.
"""
import math
import os
import sys

import bpy
import numpy as np
from mathutils import Matrix, Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import catlib as L  # noqa: E402


def args():
    a = sys.argv[sys.argv.index("--") + 1:]
    pos, opts, i = [], {"amount": 1.0, "dry": False}, 0
    while i < len(a):
        if a[i] == "--dry":
            opts["dry"] = True
            i += 1
        elif a[i].startswith("--"):
            opts[a[i][2:]] = float(a[i + 1])
            i += 2
        else:
            pos.append(a[i])
            i += 1
    return pos, opts


def bsdf(m):
    return next((n for n in m.node_tree.nodes if n.type == "BSDF_PRINCIPLED"), None) if m and m.node_tree else None


def roles(me):
    eye = [i for i, m in enumerate(me.materials) if bsdf(m) is not None and bsdf(m).inputs["Coat Weight"].default_value > 0]
    if len(eye) != 1:
        raise SystemExit("need exactly one eye (clear coat) material, got %s" % eye)
    return eye[0]


def sphere(P):
    A = np.c_[2 * P, np.ones(len(P))]
    x = np.linalg.lstsq(A, (P ** 2).sum(1), rcond=None)[0]
    c = x[:3]
    return c, math.sqrt(x[3] + c @ c)


def angles(d, side):
    return math.degrees(math.atan2(d[0] * side, d[1])), math.degrees(math.asin(max(-1.0, min(1.0, d[2]))))


def main():
    (src, dst), opts = args()
    house = os.path.normcase(os.path.abspath(os.path.join("Models", "House")))
    if os.path.normcase(os.path.abspath(dst)).startswith(house):
        raise SystemExit("refusing to write into Models/House")
    arm, ob = L.load_cat(src)
    me = ob.data
    eye_i = roles(me)
    co = L.get_co(ob)
    img = next(n.image for n in me.materials[eye_i].node_tree.nodes if n.type == "TEX_IMAGE" and n.image)
    A = L.image_array(img)
    h, w = A.shape[:2]
    lum = A[..., :3] @ np.array([0.2126, 0.7152, 0.0722])
    uv_layer = me.uv_layers.active.data
    vlum = np.ones(len(co))
    for p in me.polygons:
        if p.material_index == eye_i:
            for li, vi in zip(p.loop_indices, p.vertices):
                u, v = uv_layer[li].uv
                vlum[vi] = lum[int(np.clip(v * h, 0, h - 1)), int(np.clip(u * w, 0, w - 1))]
    emask = L.material_vertex_mask(ob, eye_i)
    cmask = ~emask  # the lid rim: whatever surrounds the eyeball
    # custom normals ride along (glTF imports them as custom split normals)
    me.calc_normals_split() if hasattr(me, "calc_normals_split") else None
    loop_n = np.array([ln.normal[:] for ln in me.loops]) if not me.has_custom_normals else \
        np.array([cn.vector[:] for cn in me.corner_normals])
    loop_v = np.array([ln.vertex_index for ln in me.loops])
    new_co, new_n = co.copy(), loop_n.copy()
    for side, name in ((-1, "left"), (1, "right")):
        idx = np.nonzero(emask & (np.sign(co[:, 0]) == side))[0]
        P = co[idx]
        c, r = sphere(P)
        d = np.linalg.norm(co - c, axis=1)
        rim = co[cmask & (d > 0.9 * r) & (d < 1.25 * r)]
        opening = rim.mean(0) - c
        opening /= np.linalg.norm(opening)
        cap = ((P - c) @ opening) > 0.6 * r
        dark = cap & (vlum[idx] < 0.04)
        if dark.sum() < 5:
            raise SystemExit("%s eye: no pupil found on the visible cap" % name)
        pupil = P[dark].mean(0) - c
        pupil /= np.linalg.norm(pupil)
        q = Vector(pupil).rotation_difference(Vector(opening))
        axis, ang = q.to_axis_angle()
        R = np.array(Matrix.Rotation(ang * opts["amount"], 3, axis))
        print("[eyes] %s: centre %s r %.1f mm, pupil yaw %+.1f pitch %+.1f, opening yaw %+.1f pitch %+.1f (yaw + = outward)"
              " -> turn %.1f deg" % ((name, np.round(c, 4), r * 1000) + angles(pupil, side) + angles(opening, side)
                                     + (math.degrees(ang) * opts["amount"],)))
        new_co[idx] = (P - c) @ R.T + c
        sel = np.isin(loop_v, idx)
        new_n[sel] = loop_n[sel] @ R.T
    if opts["dry"]:
        return
    L.set_co(ob, new_co)
    me.normals_split_custom_set([tuple(n) for n in new_n])
    me.update()
    L.export_cat(dst)
    print("[eyes] wrote", dst)


if __name__ == "__main__":
    main()
