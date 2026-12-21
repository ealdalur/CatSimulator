"""Read-only audit of how every material in the source blend maps its textures and what it emits.

blender -b Models/House/house_replica.blend --python tools/graphics_audit/blend_texmap_audit.py -- <out.json>

For each material: every Image Texture node with its image size, projection, interpolation and the chain
feeding its Vector input (TexCoord output / UVMap / Mapping type+loc+rot+scale / vector math), Principled
inputs that matter for colour and emission, and the objects using it (with object scale and dimensions).
Never saves the blend.
"""
import bpy
import json
import sys


def val(sock):
    if sock is None:
        return None
    if sock.is_linked:
        n = sock.links[0].from_node
        return "LINK:%s:%s" % (n.type, sock.links[0].from_socket.name)
    v = getattr(sock, "default_value", None)
    try:
        return [round(x, 4) for x in v]
    except TypeError:
        return round(v, 4) if isinstance(v, float) else v


def chain(sock, depth=0):
    """Describe what feeds a vector socket, recursively (Mapping, Vector Math, Reroute, TexCoord, UVMap...)."""
    if sock is None or not sock.is_linked or depth > 8:
        return None
    link = sock.links[0]
    n, out = link.from_node, link.from_socket.name
    d = {"node": n.type, "out": out}
    if n.type == "TEX_COORD":
        d["object"] = n.object.name if n.object else None
    elif n.type == "UVMAP":
        d["uv_map"] = n.uv_map
    elif n.type == "MAPPING":
        d["vector_type"] = n.vector_type
        for k in ("Location", "Rotation", "Scale"):
            if k in n.inputs:
                d[k.lower()] = val(n.inputs[k])
        d["in"] = chain(n.inputs["Vector"], depth + 1)
    elif n.type == "REROUTE":
        return chain(n.inputs[0], depth + 1)
    elif n.type in ("VECT_MATH", "MATH", "MIX", "SEPXYZ", "COMBXYZ", "SEPARATE_XYZ", "COMBINE_XYZ"):
        d["op"] = getattr(n, "operation", None) or getattr(n, "data_type", None)
        d["inputs"] = [chain(i, depth + 1) if i.is_linked else val(i) for i in n.inputs if i.enabled][:4]
    elif n.type == "GROUP":
        d["group"] = n.node_tree.name if n.node_tree else None
    else:
        d["inputs"] = [chain(i, depth + 1) for i in n.inputs if i.is_linked][:3]
    return d


def main():
    out_path = sys.argv[sys.argv.index("--") + 1] if "--" in sys.argv else "texmap_audit.json"
    users = {}
    for ob in bpy.data.objects:
        if ob.type != "MESH":
            continue
        for s in ob.material_slots:
            if s.material:
                users.setdefault(s.material.name, []).append(ob)
    res = {}
    for m in bpy.data.materials:
        if not m.use_nodes or m.name not in users:
            continue
        rec = {"images": [], "principled": None, "emission_nodes": [], "objects": []}
        for n in m.node_tree.nodes:
            if n.type == "TEX_IMAGE":
                img = n.image
                rec["images"].append({
                    "node": n.name, "image": img.name if img else None,
                    "file": img.filepath if img else None,
                    "size": list(img.size) if img else None,
                    "colorspace": img.colorspace_settings.name if img else None,
                    "projection": n.projection, "blend": round(n.projection_blend, 3),
                    "extension": n.extension, "interp": n.interpolation,
                    "vector": chain(n.inputs["Vector"]),
                    "feeds": sorted({"%s.%s" % (l.to_node.type, l.to_socket.name) for o in n.outputs for l in o.links}),
                })
            elif n.type == "BSDF_PRINCIPLED":
                rec["principled"] = {k: val(n.inputs[k]) for k in (
                    "Base Color", "Metallic", "Roughness", "Alpha", "Emission Color", "Emission Strength",
                    "Transmission Weight", "Coat Weight", "Sheen Weight", "Sheen Tint", "Subsurface Weight",
                    "Specular IOR Level") if k in n.inputs}
            elif n.type == "EMISSION":
                rec["emission_nodes"].append({"color": val(n.inputs["Color"]), "strength": val(n.inputs["Strength"])})
        out = m.node_tree.nodes.get("Material Output")
        rec["output"] = chain(out.inputs["Surface"]) if out else None
        for ob in users[m.name][:6]:
            rec["objects"].append({"name": ob.name, "scale": [round(x, 3) for x in ob.scale],
                                   "dims": [round(x, 3) for x in ob.dimensions],
                                   "uv_layers": [u.name for u in ob.data.uv_layers]})
        rec["n_objects"] = len(users[m.name])
        res[m.name] = rec
    with open(out_path, "w") as f:
        json.dump(res, f, indent=1)
    print("TEXMAP wrote", len(res), "materials to", out_path)


main()
