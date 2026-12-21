"""Read-only audit of how every textured material in house_replica.blend is mapped.

blender -b Models/House/house_replica.blend --python tools/graphics_audit/blend_material_audit.py
Writes UnrealCatSim/GraphicsAudit/Diagnostics/blend_materials.json. NEVER saves the .blend.
"""
import bpy, json, os, collections

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, "..", ".."))
OUT = os.path.join(REPO, "UnrealCatSim", "GraphicsAudit", "Diagnostics", "blend_materials.json")


def upstream(node, sock_name="Vector", depth=0, seen=None):
    """Describe what drives an image texture's vector input."""
    seen = seen or set()
    if node in seen or depth > 12:
        return ["loop"]
    seen.add(node)
    s = node.inputs.get(sock_name) if sock_name else None
    if s is None or not s.is_linked:
        return ["default_uv"] if node.type == "TEX_IMAGE" else ["unlinked"]
    l = s.links[0]
    n, out = l.from_node, l.from_socket.name
    if n.type == "TEX_COORD":
        return ["texcoord:" + out + (":" + n.object.name if n.object else "")]
    if n.type == "UVMAP":
        return ["uvmap:" + (n.uv_map or "<active>")]
    if n.type == "MAPPING":
        def iv(k):
            i = n.inputs.get(k)
            return None if i is None else ("linked" if i.is_linked else [round(v, 3) for v in i.default_value])
        tag = "mapping(%s s=%s r=%s l=%s)" % (n.vector_type, iv("Scale"), iv("Rotation"), iv("Location"))
        return [tag] + upstream(n, "Vector", depth + 1, seen)
    if n.type == "GROUP":
        return ["group:" + (n.node_tree.name if n.node_tree else "?")]
    # any other math: follow first linked vector-ish input
    for inp in n.inputs:
        if inp.is_linked:
            return [n.type] + upstream(n, inp.name, depth + 1, seen)
    return [n.type]


def material_info(mat):
    info = {"images": [], "procedural": [], "uses_attribute": []}
    if not mat.node_tree:
        return info

    def scan(tree, prefix=""):
        for n in tree.nodes:
            if n.type == "TEX_IMAGE":
                img = n.image
                info["images"].append({
                    "node": prefix + n.name, "image": img.name if img else None,
                    "size": list(img.size) if img else None,
                    "projection": n.projection, "extension": n.extension, "interp": n.interpolation,
                    "colorspace": img.colorspace_settings.name if img else None,
                    "vector": upstream(n),
                    "feeds": sorted({l.to_node.type + ":" + l.to_socket.name for o in n.outputs for l in o.links}),
                })
            elif n.type.startswith("TEX_"):
                info["procedural"].append(prefix + n.type)
            elif n.type in ("ATTRIBUTE", "VERTEX_COLOR"):
                info["uses_attribute"].append(getattr(n, "attribute_name", getattr(n, "layer_name", "")))
            elif n.type == "GROUP" and n.node_tree:
                scan(n.node_tree, prefix + n.node_tree.name + "/")
    scan(mat.node_tree)
    return info


mats = {}
for m in bpy.data.materials:
    mi = material_info(m)
    mi["users_objects"] = []
    mats[m.name] = mi

obj_report = []
for o in bpy.data.objects:
    if o.type != "MESH":
        continue
    me = o.data
    uvs = [{"name": uv.name, "active_render": uv.active_render} for uv in me.uv_layers]
    used = sorted({s.material.name for s in o.material_slots if s.material})
    for mn in used:
        mats[mn]["users_objects"].append(o.name)
    # zero-area / degenerate UV check on the render layer
    deg = None
    if me.uv_layers:
        lay = next((uv for uv in me.uv_layers if uv.active_render), me.uv_layers[0])
        us = [d.uv[0] for d in lay.data]
        vs = [d.uv[1] for d in lay.data]
        if us:
            deg = [round(min(us), 3), round(max(us), 3), round(min(vs), 3), round(max(vs), 3)]
    obj_report.append({"obj": o.name, "uv_layers": uvs, "uv_range": deg, "materials": used,
                       "modifiers": [md.type for md in o.modifiers], "scale": [round(v, 3) for v in o.scale]})

# summary: textured materials whose image vector input is not a plain UV
summary = collections.Counter()
flagged = []
for name, mi in mats.items():
    for im in mi["images"]:
        v = im["vector"]
        key = "|".join(x.split("(")[0] for x in v)
        summary[key + " proj=" + im["projection"]] += 1
        nonuv = any(x.startswith("texcoord:") and not x.startswith("texcoord:UV") for x in v) or im["projection"] != "FLAT" \
            or any(x.startswith("uvmap:") and x != "uvmap:<active>" for x in v)
        if nonuv:
            flagged.append({"material": name, "image": im["image"], "vector": v, "projection": im["projection"],
                            "objects": mi["users_objects"][:8], "n_objects": len(mi["users_objects"])})
no_uv = [r for r in obj_report if not r["uv_layers"] and any(mats[m]["images"] for m in r["materials"])]
multi_uv = [r for r in obj_report if len(r["uv_layers"]) > 1]

os.makedirs(os.path.dirname(OUT), exist_ok=True)
with open(OUT, "w") as f:
    json.dump({"summary": summary.most_common(), "flagged_nonuv_mapping": flagged,
               "textured_objects_without_uv": [r["obj"] for r in no_uv],
               "objects_with_multiple_uv": multi_uv, "materials": mats, "objects": obj_report}, f, indent=1)
print("AUDIT summary:")
for k, v in summary.most_common():
    print("AUDIT  %4d  %s" % (v, k))
print("AUDIT flagged materials:", len({x["material"] for x in flagged}), "images:", len(flagged))
print("AUDIT textured objects without UVs:", len(no_uv), "objects with >1 UV:", len(multi_uv))
