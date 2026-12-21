"""Measure UV0 density (UV units per metre of surface) per material in exported GLBs.

python -I tools/graphics_audit/glb_texel_density.py <glb root> <material substring> [...]

For every primitive whose material name contains one of the substrings, reports the median over triangles
of sqrt(UV area / surface area): for a Mapping scale s applied to world-space metres this should equal s.
Also reports the UV anisotropy (ratio of the two singular values of the UV Jacobian; 1 = not stretched).
"""
import glob
import json
import struct
import sys

import numpy as np

COMP = {5126: np.float32, 5123: np.uint16, 5125: np.uint32, 5121: np.uint8}
NCOMP = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}


def load(path):
    b = open(path, "rb").read()
    jl = struct.unpack("<I", b[12:16])[0]
    j = json.loads(b[20:20 + jl])
    off = 20 + jl
    bl = struct.unpack("<I", b[off:off + 4])[0]
    return j, b[off + 8:off + 8 + bl]


def acc(j, binc, i):
    a = j["accessors"][i]
    bv = j["bufferViews"][a["bufferView"]]
    dt = COMP[a["componentType"]]
    n = NCOMP[a["type"]]
    start = bv.get("byteOffset", 0) + a.get("byteOffset", 0)
    stride = bv.get("byteStride", 0)
    item = np.dtype(dt).itemsize * n
    if stride and stride != item:
        raw = np.frombuffer(binc, np.uint8, count=stride * a["count"], offset=start).reshape(a["count"], stride)[:, :item]
        arr = np.frombuffer(raw.tobytes(), dt).reshape(a["count"], n)
    else:
        arr = np.frombuffer(binc, dt, count=a["count"] * n, offset=start).reshape(a["count"], n)
    if a.get("normalized") and dt != np.float32:
        arr = arr.astype(np.float64) / np.iinfo(dt).max
    return arr.astype(np.float64)


def node_mats(j):
    """mesh index -> world matrix of the first node using it (glTF nodes may be nested)."""
    out = {}

    def walk(ni, parent):
        nd = j["nodes"][ni]
        m = np.eye(4)
        if "matrix" in nd:
            m = np.array(nd["matrix"]).reshape(4, 4).T
        else:
            t = nd.get("translation", [0, 0, 0]); r = nd.get("rotation", [0, 0, 0, 1]); s = nd.get("scale", [1, 1, 1])
            x, y, z, w = r
            R = np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                          [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                          [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])
            m[:3, :3] = R @ np.diag(s); m[:3, 3] = t
        m = parent @ m
        if "mesh" in nd and nd["mesh"] not in out:
            out[nd["mesh"]] = m
        for c in nd.get("children", []):
            walk(c, m)

    for sc in j.get("scenes", []):
        for ni in sc.get("nodes", []):
            walk(ni, np.eye(4))
    return out


def main():
    root, subs = sys.argv[1], [s.lower() for s in sys.argv[2:]]
    for p in sorted(glob.glob(root + "/**/*.glb", recursive=True)):
        j, binc = load(p)
        mats = node_mats(j)
        for mi, mesh in enumerate(j.get("meshes", [])):
            for prim in mesh["primitives"]:
                if "material" not in prim or "TEXCOORD_0" not in prim["attributes"]:
                    continue
                mname = j["materials"][prim["material"]].get("name", "")
                if not any(s in mname.lower() for s in subs):
                    continue
                P = acc(j, binc, prim["attributes"]["POSITION"])
                M = mats.get(mi, np.eye(4))
                P = P @ M[:3, :3].T + M[:3, 3]
                UV = acc(j, binc, prim["attributes"]["TEXCOORD_0"])
                I = acc(j, binc, prim["indices"]).astype(np.int64).reshape(-1, 3)
                e1, e2 = P[I[:, 1]] - P[I[:, 0]], P[I[:, 2]] - P[I[:, 0]]
                t1, t2 = UV[I[:, 1]] - UV[I[:, 0]], UV[I[:, 2]] - UV[I[:, 0]]
                area = 0.5 * np.linalg.norm(np.cross(e1, e2), axis=1)
                uva = 0.5 * np.abs(t1[:, 0] * t2[:, 1] - t1[:, 1] * t2[:, 0])
                ok = area > 1e-6
                if not ok.any():
                    continue
                dens = np.sqrt(uva[ok] / area[ok])
                # anisotropy via 2x2 Jacobian in the triangle's own 2D frame
                ex = e1[ok] / np.linalg.norm(e1[ok], axis=1, keepdims=True)
                nrm = np.cross(e1[ok], e2[ok]); nrm /= np.linalg.norm(nrm, axis=1, keepdims=True)
                ey = np.cross(nrm, ex)
                A = np.stack([np.stack([np.sum(e1[ok] * ex, 1), np.sum(e1[ok] * ey, 1)], 1),
                              np.stack([np.sum(e2[ok] * ex, 1), np.sum(e2[ok] * ey, 1)], 1)], 1)  # 2x2 pos
                T = np.stack([t1[ok], t2[ok]], 1)  # 2x2 uv
                try:
                    J = np.linalg.solve(A, T)
                    sv = np.linalg.svd(J, compute_uv=False)
                    aniso = sv[:, 0] / np.maximum(sv[:, 1], 1e-9)
                except np.linalg.LinAlgError:
                    aniso = np.array([np.nan])
                print("%-28s %-40s %-26s tris %6d  uv/m median %.4f (p10 %.4f p90 %.4f)  aniso median %.2f p90 %.2f" % (
                    p.replace("\\", "/").split("/")[-1], mesh.get("name", "")[:40], mname[:26], int(ok.sum()),
                    np.median(dens), np.percentile(dens, 10), np.percentile(dens, 90),
                    np.nanmedian(aniso), np.nanpercentile(aniso, 90)))


main()
