"""
Cat Simulator - headless Blender -> Unreal Engine 5.9 asset pipeline.

Usage (from the repository root, never modifies the source .blend):

    blender.exe -b Models/House/house_replica.blend --python tools/export_to_unreal.py -- \
        [--out UnrealCatSim/RawImports] [--steps all|sky,hero,doors,props,instances,lawns,meta,matfix]
        [--veh-tris 200000]

Outputs (all relative to --out):
    Sky/environment_sky.exr            4096x2048 float equirect of the *lighting* sky (SoCal_Physical_Sky, non-camera rays)
    Sky/environment_sky.hdr            same data as Radiance HDR (UE imports .hdr as a long-lat TextureCube)
    Sky/environment_sky_visible.exr/.hdr  the camera-visible sky backdrop (gradient + clouds)
    Hero/hero_<zone>.glb               merged static architecture/furniture per zone (world-space, origin = world 0)
    Hero/hero_glass.glb                every hero glass / water surface
    Doors/doors_hero.glb               every movable door leaf, pivot at hinge / track origin
    Props/props_<zone>.glb             swattable rigid props, each centred on its own bounding-box centre
    Instances/nb_chunks_*.glb          merged unique neighbourhood geometry (world-space)
    Instances/nb_instanced.glb         de-duplicated shared meshes (local space) -> ISM
    Instances/vehicles.glb             one decimated mesh per vehicle / template class (local space) -> ISM
    Instances/grass_tuft.glb           procedural 3-segment curved grass tuft for HISM scattering
    ViewTransform/view_lut.png/.json   the scene's view transform + look baked to a 64^3 LUT (game tonemapper)
    Manifests/*.json                   world_layout, doors, props, cameras, lawns, perches, easter_eggs, lighting
    (Cycles ground truth: tools/graphics_audit/render_cycles_reference.py -> UnrealCatSim/GraphicsAudit/Reference)

Coordinate contract: Blender (m, RH, Z-up)  ->  UE (cm, LH, Z-up):  P_ue = (100x, -100y, 100z)
"""
import bpy
import bmesh
import json
import math
import os
import re
import struct
import sys
import time
from collections import defaultdict
from mathutils import Matrix, Vector

# ----------------------------------------------------------------------------------------------
# Safety: this script must NEVER write the source .blend
# ----------------------------------------------------------------------------------------------
SRC_BLEND = bpy.data.filepath


@bpy.app.handlers.persistent
def _forbid_save(*_args):
    raise RuntimeError("export_to_unreal.py: saving is forbidden (source assets are read-only)")


bpy.app.handlers.save_pre.append(_forbid_save)

T0 = time.time()


def log(*a):
    print(f"[export {time.time() - T0:7.1f}s]", *a, flush=True)


# ----------------------------------------------------------------------------------------------
# Arguments
# ----------------------------------------------------------------------------------------------
def parse_args():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    opts = dict(out="UnrealCatSim/RawImports", steps="all", veh_tris=200000)
    i = 0
    while i < len(argv):
        k = argv[i].lstrip("-").replace("-", "_")
        v = argv[i + 1] if i + 1 < len(argv) else ""
        if k in ("veh_tris",):
            v = int(v)
        opts[k] = v
        i += 2
    root = os.path.abspath(os.path.join(os.path.dirname(SRC_BLEND), "..", ".."))
    opts["root"] = root
    opts["out"] = os.path.join(root, opts["out"]) if not os.path.isabs(opts["out"]) else opts["out"]
    steps = opts["steps"].split(",")
    if "all" in steps:
        steps = ["lightpath", "sky", "hero", "doors", "props", "instances", "lawns", "meta"]
    opts["steps"] = set(steps)
    return opts


OPT = parse_args()
OUT = OPT["out"]
for sub in ("Sky", "Hero", "Doors", "Props", "Instances", "Manifests"):
    os.makedirs(os.path.join(OUT, sub), exist_ok=True)

SCENE = bpy.context.scene
VIEW_LAYER = bpy.context.view_layer

HERO_ZONES = {
    "02_Yard_Pool_And_Landscaping": "yard",
    "03_House_Shell_And_Roof": "shell",
    "04_Downstairs_Interior": "downstairs",
    "05_Garage_Interior": "garage",
    "06_Upstairs_Hall_And_Bath": "upstairs_hall",
    "07_Master_Suite": "master",
    "08_Kid_Bedroom1": "kid1",
    "09_Kid_Bedroom2": "kid2",
}
NEIGHBOR_COLLECTION = "01_Neighborhood_And_Street"

GLASS_MAT_RE = re.compile(r"(glass|water)", re.I)
GLASS_EXCLUDE_RE = re.compile(r"(fiberglass|glasses_frame)", re.I)
BLADES_RE = re.compile(r"_Blades3D$")
VEHICLE_TPL_RE = re.compile(r"^(NV_Tpl_|Tpl_car_)")


# ----------------------------------------------------------------------------------------------
# Coordinate helpers
# ----------------------------------------------------------------------------------------------
def b2ue_pos(v):
    return [round(100.0 * v[0], 4), round(-100.0 * v[1], 4), round(100.0 * v[2], 4)]


def b2ue_dir(v):
    return [round(v[0], 6), round(-v[1], 6), round(v[2], 6)]


def b2ue_transform(m):
    """Blender world matrix -> dict(loc cm, quat xyzw (UE), scale) for a mesh exported in its local space."""
    loc, rot, scl = m.decompose()
    return dict(loc=b2ue_pos(loc), quat=[round(-rot.x, 7), round(rot.y, 7), round(-rot.z, 7), round(rot.w, 7)],
                scale=[round(scl.x, 6), round(scl.y, 6), round(scl.z, 6)])


def yaw_b2ue(deg):
    return -deg


def write_json(name, data):
    p = os.path.join(OUT, "Manifests", name)
    with open(p, "w") as f:
        json.dump(data, f, indent=1)
    log("wrote", p)


# ----------------------------------------------------------------------------------------------
# Scene indexing
# ----------------------------------------------------------------------------------------------
def top_collection_map():
    m = {}

    def walk(c, top):
        for ch in c.children:
            t = top or ch.name
            m[ch.name] = t
            walk(ch, t)

    walk(SCENE.collection, None)
    return m


COLL_TOP = top_collection_map()


def zone_of(obj):
    for c in obj.users_collection:
        top = COLL_TOP.get(c.name)
        if top:
            return top
    return None


def world_bbox(obj):
    pts = [obj.matrix_world @ Vector(c) for c in obj.bound_box]
    mn = Vector((min(p.x for p in pts), min(p.y for p in pts), min(p.z for p in pts)))
    mx = Vector((max(p.x for p in pts), max(p.y for p in pts), max(p.z for p in pts)))
    return mn, mx


def union_bbox(objs):
    mn = Vector((1e9, 1e9, 1e9))
    mx = Vector((-1e9, -1e9, -1e9))
    for o in objs:
        a, b = world_bbox(o)
        mn = Vector((min(mn.x, a.x), min(mn.y, a.y), min(mn.z, a.z)))
        mx = Vector((max(mx.x, b.x), max(mx.y, b.y), max(mx.z, b.z)))
    return mn, mx


# Working collection for temporary realized/merged objects (lives only in memory)
TMP_COLL = bpy.data.collections.new("__CATSIM_EXPORT_TMP__")
SCENE.collection.children.link(TMP_COLL)
ZONE_OVERRIDE = {}  # tmp object name -> zone


def realize_collection_instance(empty, zone, name_prefix=None):
    """Make the objects of a collection-instance empty real (shared data, in-memory only)."""
    coll = empty.instance_collection
    base = empty.matrix_world @ Matrix.Translation(-coll.instance_offset)
    out = []
    for src in coll.all_objects:
        if src.type == "EMPTY" and src.instance_type == "COLLECTION" and src.instance_collection:
            # nested instance: realize recursively with composed transform
            tmp_empty = src.copy()
            tmp_empty.matrix_world = base @ src.matrix_world
            TMP_COLL.objects.link(tmp_empty)
            out += realize_collection_instance(tmp_empty, zone, name_prefix)
            continue
        if src.type not in ("MESH", "CURVE", "FONT"):
            continue
        ob = src.copy()
        ob.parent = None
        ob.matrix_world = base @ src.matrix_world
        ob.name = f"{name_prefix or empty.name}__{src.name}"
        ob["_inst_root"] = empty.name
        TMP_COLL.objects.link(ob)
        ZONE_OVERRIDE[ob.name] = zone
        out.append(ob)
    return out


def all_scene_geometry():
    """Every renderable geometry object of the live scene (+ realized hero collection instances)."""
    geo = []
    vehicle_instances = []
    template_instances = []
    for o in list(SCENE.objects):
        z = zone_of(o)
        if z is None or z == "10_Lighting_And_Cameras" or o.name.startswith("__CATSIM"):
            continue
        if o.type == "EMPTY" and o.instance_type == "COLLECTION" and o.instance_collection:
            tpl = o.instance_collection.name
            if VEHICLE_TPL_RE.match(tpl):
                vehicle_instances.append(o)
            elif z in HERO_ZONES:
                geo += realize_collection_instance(o, z)
            else:
                template_instances.append(o)
            continue
        if o.type in ("MESH", "CURVE", "FONT") and not o.hide_render:
            geo.append(o)
    return geo, vehicle_instances, template_instances


def obj_zone(o):
    return ZONE_OVERRIDE.get(o.name) or zone_of(o)


# ----------------------------------------------------------------------------------------------
# Material normalisation (in-memory only): make Cycles node graphs glTF-exportable
# ----------------------------------------------------------------------------------------------
_IMAGE_OK = {}


def _image_ok(img):
    """True if the glTF exporter can read this image (not UDIM-tiled, file present or packed)."""
    if img is None:
        return False
    if img.name in _IMAGE_OK:
        return _IMAGE_OK[img.name]
    ok = True
    if img.source == "TILED":
        ok = False
    elif img.source == "FILE" and not img.packed_file:
        ok = os.path.isfile(bpy.path.abspath(img.filepath, library=img.library))
    elif img.source in ("MOVIE", "SEQUENCE", "VIEWER"):
        ok = False
    _IMAGE_OK[img.name] = ok
    return ok


def _strip_bad_images(nt):
    """Remove image nodes whose pixels cannot be exported (in-memory only, never saved)."""
    for n in list(nt.nodes):
        if n.bl_idname == "ShaderNodeTexImage" and not _image_ok(n.image):
            nt.nodes.remove(n)
        elif n.bl_idname == "ShaderNodeGroup" and n.node_tree is not None and n.node_tree.name not in _GROUPS_DONE:
            _GROUPS_DONE.add(n.node_tree.name)
            _strip_bad_images(n.node_tree)


_GROUPS_DONE = set()


def _upstream_image(sock, depth=0):
    if depth > 8 or not sock.is_linked:
        return None
    n = sock.links[0].from_node
    if n.bl_idname == "ShaderNodeTexImage" and n.image:
        return n
    for inp in n.inputs:
        if inp.type in ("RGBA", "VALUE", "VECTOR") and inp.is_linked:
            r = _upstream_image(inp, depth + 1)
            if r:
                return r
    return None


_IMG_STATS = {}


def _image_stats(img):
    """(mean linear RGB, alpha min, fraction of alpha texels strictly between 0.1 and 0.9) of an image, cached.
    Byte sRGB images come back from Image.pixels as encoded values, so they are linearised for the mean."""
    if img is None:
        return None
    key = img.name
    if key in _IMG_STATS:
        return _IMG_STATS[key]
    import numpy as np
    res = None
    try:
        w, h = img.size
        ch = img.channels
        if w > 0 and h > 0 and ch >= 3:
            px = np.empty(w * h * ch, np.float32)
            img.pixels.foreach_get(px)
            px = px.reshape(-1, ch)[::7]
            rgb = px[:, :3].astype(np.float64)
            if not img.is_float and img.colorspace_settings.name.lower().startswith("srgb"):
                rgb = np.where(rgb <= 0.04045, rgb / 12.92, ((rgb + 0.055) / 1.055) ** 2.4)
            a = px[:, 3] if ch >= 4 else np.ones(len(px), np.float32)
            res = (rgb.mean(axis=0).tolist(), float(a.min()), float(((a > 0.1) & (a < 0.9)).mean()))
    except Exception as e:  # noqa: BLE001
        log("  image stats failed for %s: %s" % (img.name, e))
    _IMG_STATS[key] = res
    return res


def _mix_inputs(n):
    """(factor socket, colour A socket, colour B socket) of a legacy MixRGB or a 4.x Mix node in RGBA mode."""
    if n.bl_idname == "ShaderNodeMixRGB":
        return n.inputs[0], n.inputs[1], n.inputs[2]
    fac = next((i for i in n.inputs if i.name == "Factor" and i.enabled), n.inputs[0])
    cols = [i for i in n.inputs if i.type == "RGBA" and i.enabled]
    return fac, (cols[0] if cols else None), (cols[1] if len(cols) > 1 else None)


def _blend(mode, a, b, f):
    if mode == "MULTIPLY":
        return a * (1.0 - f + f * b)
    if mode == "ADD":
        return a + f * b
    if mode == "SUBTRACT":
        return a - f * b
    if mode == "SCREEN":
        return 1.0 - (1.0 - f * b) * (1.0 - a)
    if mode == "DARKEN":
        return a + f * (min(a, b) - a)
    if mode == "LIGHTEN":
        return a + f * (max(a, b) - a)
    return a + f * (b - a)  # MIX, OVERLAY, SOFT_LIGHT... ~ linear blend


def _estimate_color(sock, depth=0):
    """Approximate constant RGBA for a colour chain (procedural textures ~ mid value, images ~ their mean)."""
    if not sock.is_linked or depth > 8:
        v = sock.default_value
        try:
            return [v[0], v[1], v[2], 1.0]
        except TypeError:
            return [float(v)] * 3 + [1.0]
    n = sock.links[0].from_node
    t = n.bl_idname
    if t == "ShaderNodeTexImage":
        st = _image_stats(n.image)
        if st:
            if sock.links[0].from_socket.name == "Alpha":
                return [1.0, 1.0, 1.0, 1.0]
            return list(st[0]) + [1.0]
        return [0.5, 0.5, 0.5, 1.0]
    if t == "NodeReroute":
        return _estimate_color(n.inputs[0], depth + 1)
    if t in ("ShaderNodeMix", "ShaderNodeMixRGB") and (t == "ShaderNodeMixRGB" or n.data_type == "RGBA"):
        fs, sa, sb = _mix_inputs(n)
        if sa is not None and sb is not None:
            f = max(0.0, min(1.0, _estimate_value(fs, depth + 1)))
            a = _estimate_color(sa, depth + 1)
            b = _estimate_color(sb, depth + 1)
            return [_blend(n.blend_type, a[i], b[i], f) for i in range(3)] + [1.0]
    if t == "ShaderNodeInvert":
        f = _estimate_value(n.inputs[0], depth + 1)
        c = _estimate_color(n.inputs[1], depth + 1)
        return [c[i] + f * ((1.0 - c[i]) - c[i]) for i in range(3)] + [1.0]
    if t == "ShaderNodeGamma":
        c = _estimate_color(n.inputs[0], depth + 1)
        g = _estimate_value(n.inputs[1], depth + 1)
        return [max(0.0, c[i]) ** g for i in range(3)] + [1.0]
    if t == "ShaderNodeHueSaturation":
        c = _estimate_color(n.inputs["Color"], depth + 1)
        v = _estimate_value(n.inputs["Value"], depth + 1)
        s = _estimate_value(n.inputs["Saturation"], depth + 1)
        l = 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]
        return [max(0.0, (l + (c[i] - l) * s) * v) for i in range(3)] + [1.0]
    if t == "ShaderNodeBrightContrast":
        c = _estimate_color(n.inputs["Color"], depth + 1)
        br = _estimate_value(n.inputs["Bright"], depth + 1)
        co = _estimate_value(n.inputs["Contrast"], depth + 1)
        return [max(0.0, (1.0 + co) * c[i] + br - co * 0.5) for i in range(3)] + [1.0]
    if t == "ShaderNodeValToRGB":
        # evaluate the ramp over the estimated factor distribution (procedural noise ~ 0.5 +/- 0.15)
        f = _estimate_value(n.inputs["Fac"] if "Fac" in n.inputs else n.inputs[0], depth + 1)
        offs = (-0.3, -0.2, -0.1, 0.0, 0.1, 0.2, 0.3)
        wts = (0.04, 0.11, 0.21, 0.28, 0.21, 0.11, 0.04)
        c = [0.0] * 4
        for o, w in zip(offs, wts):
            e = n.color_ramp.evaluate(max(0.0, min(1.0, f + o * 0.5)))
            for i in range(4):
                c[i] += w * e[i]
        return c
    if t == "ShaderNodeRGB":
        return list(n.outputs[0].default_value)
    for inp in n.inputs:
        if inp.type == "RGBA":
            return _estimate_color(inp, depth + 1)
    return [0.5, 0.5, 0.5, 1.0]


_MATH_OPS = {
    "ADD": lambda a, b: a + b, "SUBTRACT": lambda a, b: a - b, "MULTIPLY": lambda a, b: a * b,
    "DIVIDE": lambda a, b: a / b if abs(b) > 1e-9 else 0.0, "MINIMUM": min, "MAXIMUM": max,
    "POWER": lambda a, b: abs(a) ** b, "GREATER_THAN": lambda a, b: float(a > b), "LESS_THAN": lambda a, b: float(a < b),
}


def _estimate_value(sock, depth=0):
    if not sock.is_linked or depth > 8:
        v = sock.default_value
        try:
            return float(v)
        except TypeError:
            return float(sum(v[:3]) / 3.0)
    n = sock.links[0].from_node
    t = n.bl_idname
    if t == "ShaderNodeValue":
        return float(n.outputs[0].default_value)
    if t == "NodeReroute":
        return _estimate_value(n.inputs[0], depth + 1)
    if t in ("ShaderNodeTexNoise", "ShaderNodeTexVoronoi", "ShaderNodeTexMusgrave", "ShaderNodeTexWave",
             "ShaderNodeTexMagic", "ShaderNodeTexGradient", "ShaderNodeTexWhiteNoise"):
        return 0.5
    if t == "ShaderNodeMath":
        a = _estimate_value(n.inputs[0], depth + 1)
        b = _estimate_value(n.inputs[1], depth + 1)
        op = _MATH_OPS.get(n.operation)
        if op is None and n.operation == "MULTIPLY_ADD":
            v = a * b + _estimate_value(n.inputs[2], depth + 1)
        else:
            v = op(a, b) if op else a
        return max(0.0, min(1.0, v)) if n.use_clamp else v
    if t == "ShaderNodeMapRange":
        v = _estimate_value(n.inputs[0], depth + 1)
        f0, f1, t0, t1 = (float(n.inputs[i].default_value) for i in (1, 2, 3, 4))
        x = (v - f0) / (f1 - f0) if abs(f1 - f0) > 1e-9 else 0.0
        if n.clamp:
            x = max(0.0, min(1.0, x))
        return t0 + x * (t1 - t0)
    if n.bl_idname == "ShaderNodeValToRGB":
        els = n.color_ramp.elements
        return sum(sum(e.color[:3]) / 3 for e in els) / len(els)
    for inp in n.inputs:
        if inp.type == "VALUE" and not inp.is_linked:
            return float(inp.default_value)
    return 0.5


NORMALISED = set()
NESTED_MIX = set()  # materials whose nested shader mix was reduced to its first Principled BSDF (normalise_material)
PRUNED_OUTPUTS = set()  # materials whose other (engine-targeted) material outputs were removed (normalise_material)
BASE_TINT = {}   # material -> linear RGB factor the texture chain applies on average (written as baseColorFactor)
ALPHA_FIX = {}   # material -> "OPAQUE" | "MASK" for texture alpha that must not export as BLEND
TRANSLUCENT = {}  # material -> optics of transmissive / translucent surfaces (Manifests/_translucent_materials.json)
SHEEN = {}        # material -> Principled sheen (weight, linear tint, roughness) for UE's FabricSheen master
OPAQUE = set()    # materials whose surface is a plain opaque Principled (no transmission, constant alpha 1)
SOFT_ALPHA = set()  # texture alpha that stays glTF BLEND (translucent in UE)


def _light_path_rays(sock, depth=0):
    """Light Path outputs ("Is Shadow Ray", ...) that drive a Mix Shader factor, through Math / Clamp nodes."""
    if depth > 6 or not sock.is_linked:
        return set()
    l = sock.links[0]
    n = l.from_node
    if n.bl_idname == "ShaderNodeLightPath":
        return {l.from_socket.name}
    if n.bl_idname in ("ShaderNodeMath", "ShaderNodeClamp", "NodeReroute"):
        r = set()
        for i in n.inputs:
            r |= _light_path_rays(i, depth + 1)
        return r
    return set()


def light_path_transparency(mat):
    """Cycles' light-path glass trick: the surface output is a Mix Shader whose factor comes from Light Path ray
    flags (Is Shadow Ray / Is Diffuse Ray ...) and whose second input is a Transparent BSDF - shadow and bounce rays
    pass the pane as plain transparency (no Fresnel, no refraction) while camera / glossy rays see the glass. The
    house uses it on every window and frosted pane (Window_Glass, Glass_Frosted). Returns {rays, color} or None."""
    if mat is None or not mat.node_tree:
        return None
    nt = mat.node_tree
    out = next((n for n in nt.nodes if n.bl_idname == "ShaderNodeOutputMaterial" and n.is_active_output), None) \
        or next((n for n in nt.nodes if n.bl_idname == "ShaderNodeOutputMaterial"), None)
    if out is None or not out.inputs["Surface"].is_linked:
        return None
    mix = out.inputs["Surface"].links[0].from_node
    if mix.bl_idname != "ShaderNodeMixShader" or not mix.inputs[2].is_linked:
        return None
    tr = mix.inputs[2].links[0].from_node  # factor 1 selects the second shader input
    if tr.bl_idname != "ShaderNodeBsdfTransparent" or tr.inputs["Color"].is_linked:
        return None
    rays = _light_path_rays(mix.inputs[0])
    if not rays:
        return None
    r = dict(rays=sorted(rays), color=[round(float(x), 4) for x in tr.inputs["Color"].default_value[:3]])
    # what camera / glossy rays see: a Mix(fac, A, B) of a Principled and a Translucent BSDF (the shower curtain) is
    # recorded as the Translucent weight, so UE splits the fabric into the same diffuse reflection / Lambertian
    # transmission fractions (TwoSidedFoliage BaseColor / SubsurfaceColor)
    surf = mix.inputs[1].links[0].from_node if mix.inputs[1].is_linked else None
    if surf is not None and surf.bl_idname == "ShaderNodeMixShader" and not surf.inputs[0].is_linked \
            and surf.inputs[1].is_linked and surf.inputs[2].is_linked:
        a, b = (surf.inputs[i].links[0].from_node.bl_idname for i in (1, 2))
        fac = float(surf.inputs[0].default_value)
        if {a, b} == {"ShaderNodeBsdfPrincipled", "ShaderNodeBsdfTranslucent"}:
            r["translucent_weight"] = round(fac if b == "ShaderNodeBsdfTranslucent" else 1.0 - fac, 4)
    return r


# ----------------------------------------------------------------------------------------------
# Texture-space chain bake: an image followed by colour operations (Mix, Hue/Saturation, Color Ramp, Curves,
# Invert, Math...) is baked by Cycles into a new texture in the image's own UV space, so UE gets the per-texel
# result Cycles computes instead of "texture x average tint" (which clamped brightening chains, flattened ramps and
# dropped roughness inverts). Chains with procedural textures or geometry/view inputs are not texture-space
# functions and keep the estimate.
# ----------------------------------------------------------------------------------------------
_CHAIN_OPS = {
    "ShaderNodeMix", "ShaderNodeMixRGB", "ShaderNodeInvert", "ShaderNodeGamma", "ShaderNodeHueSaturation",
    "ShaderNodeBrightContrast", "ShaderNodeValToRGB", "ShaderNodeRGBCurve", "ShaderNodeFloatCurve", "ShaderNodeMath",
    "ShaderNodeMapRange", "ShaderNodeClamp", "ShaderNodeSeparateColor", "ShaderNodeCombineColor",
    "ShaderNodeSeparateRGB", "ShaderNodeCombineRGB", "ShaderNodeRGB", "ShaderNodeValue", "NodeReroute",
    "ShaderNodeRGBToBW",
}
_PASSTHROUGH = {"NodeReroute", "ShaderNodeSeparateColor", "ShaderNodeSeparateRGB"}
BAKED_CHAINS = {}  # "material/socket" -> baked texture file name
_BAKE_CTX = {}


def _chain_nodes(sock, images, ops, depth=0):
    """Collect the image and colour-op nodes feeding sock; False if anything else (procedural, geometry, group,
    linked vector input outside an image) is upstream. Image Vector inputs are not followed."""
    if depth > 24 or not sock.is_linked:
        return True
    n = sock.links[0].from_node
    if n.bl_idname == "ShaderNodeTexImage":
        if n.image is None:
            return False
        images[n.name] = n
        return True
    if n.bl_idname not in _CHAIN_OPS:
        return False
    ops[n.name] = n
    for i in n.inputs:
        if i.is_linked and i.enabled:
            if i.type == "VECTOR":
                return False
            if not _chain_nodes(i, images, ops, depth + 1):
                return False
    return True


def _bake_context():
    if _BAKE_CTX:
        return _BAKE_CTX
    sc = bpy.data.scenes.new("__CATSIM_BAKE__")
    sc.render.engine = "CYCLES"
    sc.cycles.device = "CPU"
    sc.cycles.samples = 4
    sc.render.bake.margin = 0
    me = bpy.data.meshes.new("__catsim_bake_plane")
    me.from_pydata([(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)], [], [(0, 1, 2, 3)])
    uv = me.uv_layers.new(name="UVMap")
    for li, co in zip(me.polygons[0].loop_indices, ((0, 0), (1, 0), (1, 1), (0, 1))):
        uv.data[li].uv = co
    ob = bpy.data.objects.new("__catsim_bake_plane", me)
    sc.collection.objects.link(ob)
    _BAKE_CTX.update(scene=sc, obj=ob, dir=os.path.join(OUT, "Baked"))
    os.makedirs(_BAKE_CTX["dir"], exist_ok=True)
    return _BAKE_CTX


def bake_chain(mat, surf, sock_name, srgb):
    """Replace the chain feeding surf.inputs[sock_name] with a Cycles-baked texture when it is a texture-space
    function of one image coordinate. Returns True when baked."""
    sock = surf.inputs.get(sock_name)
    if sock is None or not sock.is_linked:
        return False
    images, ops = {}, {}
    if not _chain_nodes(sock, images, ops) or not images:
        return False
    if all(n.bl_idname in _PASSTHROUGH for n in ops.values()):
        return False  # a direct image (or a channel of one): exported as is
    imgs = list(images.values())
    vec = {(l.from_node.name, l.from_socket.identifier) if (l := (i.inputs["Vector"].links[0] if i.inputs["Vector"].is_linked else None)) else None
           for i in imgs}
    if len(vec) != 1 or len({(i.projection, i.extension) for i in imgs}) != 1:
        return False  # images on different coordinates: not one texture-space function
    import numpy as np
    w = min(4096, max(64, max(i.image.size[0] for i in imgs)))
    h = min(4096, max(64, max(i.image.size[1] for i in imgs)))
    ctx = _bake_context()
    tmp = mat.copy()
    nt = tmp.node_tree
    try:
        tc = nt.nodes.new("ShaderNodeTexCoord")
        for i in imgs:
            nt.links.new(tc.outputs["UV"], nt.nodes[i.name].inputs["Vector"])
            nt.nodes[i.name].projection = "FLAT"
        src = nt.nodes[surf.name].inputs[sock_name].links[0].from_socket
        em = nt.nodes.new("ShaderNodeEmission")
        em.inputs["Strength"].default_value = 1.0
        nt.links.new(src, em.inputs["Color"])
        mo = nt.nodes.new("ShaderNodeOutputMaterial")
        nt.links.new(em.outputs[0], mo.inputs["Surface"])
        # only the bake output may remain: Cycles prefers an output targeted at CYCLES over an ALL one whatever
        # is_active_output says, so the shrub leaves (Cycles + EEVEE outputs) baked their BSDF as black emission
        for n in [n for n in nt.nodes if n.bl_idname == "ShaderNodeOutputMaterial" and n != mo]:
            nt.nodes.remove(n)
        mo.is_active_output = True
        target = bpy.data.images.new("__catsim_bake_target", w, h, alpha=False, float_buffer=True)
        tn = nt.nodes.new("ShaderNodeTexImage")
        tn.image = target
        nt.nodes.active = tn
        ob = ctx["obj"]
        ob.data.materials.clear()
        ob.data.materials.append(tmp)
        vl = ctx["scene"].view_layers[0]
        vl.objects.active = ob
        ob.select_set(True, view_layer=vl)
        with bpy.context.temp_override(scene=ctx["scene"], view_layer=vl, active_object=ob, object=ob,
                                       selected_objects=[ob], selected_editable_objects=[ob]):
            bpy.ops.object.bake(type="EMIT", margin=0, use_clear=True)
        px = np.empty(w * h * 4, np.float32)
        target.pixels.foreach_get(px)
        rgb = np.clip(px.reshape(h, w, 4)[..., :3], 0.0, 1.0)
        if srgb:
            rgb = np.where(rgb <= 0.0031308, rgb * 12.92, 1.055 * np.power(rgb, 1.0 / 2.4) - 0.055)
        fname = re.sub(r"[^A-Za-z0-9_.-]", "_", "%s__%s.png" % (mat.name, sock_name.replace(" ", "")))
        path = os.path.join(ctx["dir"], fname)
        import OpenImageIO as oiio
        buf = oiio.ImageBuf(oiio.ImageSpec(w, h, 3, oiio.UINT8))
        buf.set_pixels(oiio.ROI(0, w, 0, h, 0, 1, 0, 3), np.ascontiguousarray(rgb[::-1]))  # Blender rows are bottom-up
        if not buf.write(path):
            raise RuntimeError(buf.geterror())
        bpy.data.images.remove(target)
    finally:
        ob = ctx["obj"]
        # the glTF exporter's use_selection sees objects selected in *any* scene's view layer: a plane left
        # selected here rode along into every later GLB (and became the lawn's HISM tuft mesh in v11)
        ob.select_set(False, view_layer=ctx["scene"].view_layers[0])
        ob.data.materials.clear()
        bpy.data.materials.remove(tmp)
    img = bpy.data.images.load(path, check_existing=True)
    img.colorspace_settings.name = "sRGB" if srgb else "Non-Color"
    ref = imgs[0]
    mnt = mat.node_tree
    node = mnt.nodes.new("ShaderNodeTexImage")
    node.image = img
    node.interpolation, node.projection, node.extension = ref.interpolation, ref.projection, ref.extension
    node.projection_blend = ref.projection_blend
    v = next(iter(vec))
    if v is not None:
        mnt.links.new(mnt.nodes[v[0]].outputs[v[1]], node.inputs["Vector"])
    mnt.links.new(node.outputs["Color"], sock)
    BAKED_CHAINS["%s/%s" % (mat.name, sock_name)] = fname
    return True


def _cutout_mask(mix):
    """The image node of a binary cut-out Mix(mask, Transparent, shader): factor 1 shows the shader, so the mask is
    the alpha. Followed through Reroutes and a Bright/Contrast with Bright 0 (contrast pivots on 0.5, so the 0.5
    cut-off is unchanged). None when the factor is anything else or the mask has soft edges."""
    if mix.bl_idname != "ShaderNodeMixShader" or not mix.inputs[0].is_linked or not mix.inputs[1].is_linked \
            or mix.inputs[1].links[0].from_node.bl_idname != "ShaderNodeBsdfTransparent":
        return None
    n = mix.inputs[0].links[0].from_node
    while n.bl_idname == "NodeReroute" or (n.bl_idname == "ShaderNodeBrightContrast"
                                           and not n.inputs["Bright"].is_linked and not n.inputs["Contrast"].is_linked
                                           and abs(n.inputs["Bright"].default_value) < 1e-4
                                           and n.inputs["Contrast"].default_value > -0.5):
        s = n.inputs[0] if n.bl_idname == "NodeReroute" else n.inputs["Color"]
        if not s.is_linked:
            return None
        n = s.links[0].from_node
    if n.bl_idname != "ShaderNodeTexImage" or n.image is None or n.inputs["Vector"].is_linked:
        return None
    import numpy as np
    img = n.image
    try:
        px = np.empty(img.size[0] * img.size[1] * img.channels, np.float32)
        img.pixels.foreach_get(px)
    except Exception:  # noqa: BLE001
        return None
    v = px.reshape(-1, img.channels)[::7, 0]
    return n if v.size and ((v > 0.1) & (v < 0.9)).mean() < 0.15 else None


def normalise_material(mat):
    if mat is None or mat.name in NORMALISED or not mat.use_nodes or not mat.node_tree:
        return
    NORMALISED.add(mat.name)
    nt = mat.node_tree
    _strip_bad_images(nt)
    out = next((n for n in nt.nodes if n.bl_idname == "ShaderNodeOutputMaterial" and n.is_active_output), None) \
        or next((n for n in nt.nodes if n.bl_idname == "ShaderNodeOutputMaterial"), None)
    if out is None:
        return
    # One output for every engine. Blender 5.2's glTF exporter flattens the material for EEVEE
    # (InlineShaderNodes.from_material), which skips an output targeted at CYCLES only; 5.1 reads the active
    # output and Cycles (the reference) its CYCLES-targeted one. The shrub leaves carry a CYCLES output and an
    # EEVEE copy behind a Light Path mix that flattens to an empty surface, so the edits below never reached
    # 5.2's export (grey shrubs). The kept output is the one 5.1 exported, now targeted at ALL engines.
    for n in [n for n in nt.nodes if n.bl_idname == "ShaderNodeOutputMaterial" and n != out]:
        nt.nodes.remove(n)
        PRUNED_OUTPUTS.add(mat.name)
    out.target = "ALL"
    out.is_active_output = True
    if not out.inputs["Surface"].is_linked:
        return
    surf = out.inputs["Surface"].links[0].from_node
    # Mix(Transparent, Principled) -> Principled with Alpha
    if surf.bl_idname == "ShaderNodeMixShader":
        a = surf.inputs[1].links[0].from_node if surf.inputs[1].is_linked else None
        b = surf.inputs[2].links[0].from_node if surf.inputs[2].is_linked else None
        bsdf = next((x for x in (a, b) if x and x.bl_idname == "ShaderNodeBsdfPrincipled"), None)
        transp = next((x for x in (a, b) if x and x.bl_idname == "ShaderNodeBsdfTransparent"), None)
        if bsdf:
            if transp and surf.inputs[0].is_linked and not bsdf.inputs["Alpha"].is_linked:
                fac_src = surf.inputs[0].links[0].from_socket
                if transp == a:
                    nt.links.new(fac_src, bsdf.inputs["Alpha"])
                else:
                    inv = nt.nodes.new("ShaderNodeMath")
                    inv.operation = "SUBTRACT"
                    inv.inputs[0].default_value = 1.0
                    nt.links.new(fac_src, inv.inputs[1])
                    nt.links.new(inv.outputs[0], bsdf.inputs["Alpha"])
            nt.links.new(bsdf.outputs[0], out.inputs["Surface"])
            surf = bsdf
    if surf.bl_idname in ("ShaderNodeMixShader", "ShaderNodeAddShader"):
        # Nested shader mixes (the front-yard shrub leaves: Mix(mask, Transparent, Mix(Principled, Translucent)),
        # car paints, figure hair) are left to the glTF exporter to resolve, and its result depends on the Blender
        # release: 5.1 takes the first Principled BSDF upstream of the output, 5.2 finds none and writes an empty
        # material (untextured grey shrubs). Do 5.1's choice here so every release gets a plain Principled. The
        # translucency mixed around it is dropped, as 5.1's exporter dropped it; an outer Mix(mask, Transparent, ..)
        # cut-out becomes the Principled's alpha (MASK) - the leaves are rectangular cards, ~57% of each one
        # outside the leaf, which 5.1 drew as the texture's black surround and 5.2 as a grey sheet.
        up, stack = set(), [surf]
        while stack:
            n = stack.pop()
            if n in up:
                continue
            up.add(n)
            stack.extend(i.links[0].from_node for i in n.inputs if i.is_linked)
        bsdf = next((n for n in nt.nodes if n.bl_idname == "ShaderNodeBsdfPrincipled" and n in up), None)
        if bsdf is not None:
            mask = _cutout_mask(surf) if not bsdf.inputs["Alpha"].is_linked else None
            if mask is not None:
                nt.links.new(mask.outputs["Color"], bsdf.inputs["Alpha"])
                ALPHA_FIX[mat.name] = "MASK"
            nt.links.new(bsdf.outputs[0], out.inputs["Surface"])
            NESTED_MIX.add(mat.name)
            surf = bsdf
    if surf.bl_idname == "ShaderNodeBsdfGlass":
        p = nt.nodes.new("ShaderNodeBsdfPrincipled")
        p.inputs["Base Color"].default_value = surf.inputs["Color"].default_value
        p.inputs["Roughness"].default_value = surf.inputs["Roughness"].default_value
        if "Transmission Weight" in p.inputs:
            p.inputs["Transmission Weight"].default_value = 1.0
        nt.links.new(p.outputs[0], out.inputs["Surface"])
        surf = p
    if surf.bl_idname == "ShaderNodeEmission":
        p = nt.nodes.new("ShaderNodeBsdfPrincipled")
        col = _estimate_color(surf.inputs["Color"])
        p.inputs["Base Color"].default_value = (0, 0, 0, 1)
        p.inputs["Emission Color"].default_value = col
        p.inputs["Emission Strength"].default_value = surf.inputs["Strength"].default_value
        img = _upstream_image(surf.inputs["Color"])
        if img:
            nt.links.new(img.outputs["Color"], p.inputs["Emission Color"])
        nt.links.new(p.outputs[0], out.inputs["Surface"])
        surf = p
    if surf.bl_idname != "ShaderNodeBsdfPrincipled":
        return
    # Record transmissive / constant-translucent surfaces so the UE build routes them to the glass masters by their
    # actual optics instead of their names (bulb covers, soap bottles, acrylic, shelves all missed the name rules).
    tw = surf.inputs.get("Transmission Weight")
    trans = 0.0 if tw is None else (1.0 if tw.is_linked else float(tw.default_value))
    alpha = surf.inputs["Alpha"]
    aval = 1.0 if alpha.is_linked else float(alpha.default_value)
    if trans > 0.3 or aval < 0.95:
        rough = surf.inputs["Roughness"]
        TRANSLUCENT[mat.name] = dict(
            transmission=round(trans, 4), alpha=round(aval, 4),
            roughness=round(_estimate_value(rough) if rough.is_linked else float(rough.default_value), 4),
            base=[round(x, 4) for x in _estimate_color(surf.inputs["Base Color"])[:3]])
    elif not alpha.is_linked:
        # Plainly opaque Principled: the UE build must not route it to glass by name ("Bulb_Pract_Frosted" is a
        # white diffuse shade in Cycles, not frosted glass).
        OPAQUE.add(mat.name)
    sw = surf.inputs.get("Sheen Weight")
    if sw is not None and not sw.is_linked and sw.default_value > 0.02:
        st_ = surf.inputs.get("Sheen Tint")
        sr_ = surf.inputs.get("Sheen Roughness")
        SHEEN[mat.name] = dict(weight=round(float(sw.default_value), 4),
                               tint=[round(x, 4) for x in (_estimate_color(st_)[:3] if st_ is not None else [1.0, 1.0, 1.0])],
                               roughness=round(float(sr_.default_value) if sr_ is not None and not sr_.is_linked else 0.5, 4))
    # Alpha from a texture's alpha channel: glTF gets alphaMode BLEND for any linked alpha, and blended translucency
    # in UE (Lumen especially) is lit from the coarse translucency volume - figurines, labels and seats glowed white.
    # Fully opaque textures become OPAQUE, binary cut-outs MASK; only genuinely soft alpha stays BLEND.
    al = surf.inputs["Alpha"]
    if al.is_linked and mat.name not in ALPHA_FIX:
        aimg = _upstream_image(al)
        st = _image_stats(aimg.image) if aimg else None
        if st is not None and al.links[0].from_node == aimg:
            if st[1] >= 0.9:
                nt.links.remove(al.links[0])
                al.default_value = 1.0
                ALPHA_FIX[mat.name] = "OPAQUE"
            elif st[2] < 0.15:
                ALPHA_FIX[mat.name] = "MASK"
        if mat.name not in ALPHA_FIX:
            SOFT_ALPHA.add(mat.name)
    # Texture-space chains are baked by Cycles first (exact); what remains below is the estimate path.
    for name, srgb in (("Base Color", True), ("Roughness", False), ("Metallic", False)):
        try:
            bake_chain(mat, surf, name, srgb)
        except Exception as e:  # noqa: BLE001
            log("  chain bake failed for %s/%s: %s" % (mat.name, name, e))
    # Base colour: direct image, else first upstream image, else estimated constant
    bc = surf.inputs["Base Color"]
    if bc.is_linked and bc.links[0].from_node.bl_idname != "ShaderNodeTexImage":
        img = _upstream_image(bc)
        if img:
            # keep the chain's average effect on the texture (tints, multiplies, colour mixes) as baseColorFactor:
            # factor = estimate(chain) / mean(texture), applied to the GLB by fix_glb_materials
            st = _image_stats(img.image)
            if st is not None:
                est = _estimate_color(bc)
                tint = [max(0.0, min(1.0, est[i] / st[0][i])) if st[0][i] > 1e-4 else 1.0 for i in range(3)]
                if max(abs(x - 1.0) for x in tint) > 0.02:
                    BASE_TINT[mat.name] = tint
            nt.links.new(img.outputs["Color"], bc)
        else:
            col = _estimate_color(bc)
            nt.links.remove(bc.links[0])
            bc.default_value = col
    for name in ("Roughness", "Metallic"):
        s = surf.inputs[name]
        if s.is_linked and s.links[0].from_node.bl_idname not in ("ShaderNodeTexImage", "ShaderNodeSeparateColor",
                                                                    "ShaderNodeSeparateRGB"):
            img = _upstream_image(s)
            if img:
                nt.links.new(img.outputs["Color"], s)
            else:
                v = _estimate_value(s)
                nt.links.remove(s.links[0])
                s.default_value = max(0.0, min(1.0, v))
    nrm = surf.inputs["Normal"]
    if nrm.is_linked and nrm.links[0].from_node.bl_idname != "ShaderNodeNormalMap":
        nt.links.remove(nrm.links[0])


# ----------------------------------------------------------------------------------------------
# Texture-coordinate baking
#
# glTF can only express UV0 (+ KHR_texture_transform). The source scene maps most architecture,
# furniture and landscape with Geometry>Position (world space) or Object coordinates through a
# Mapping node and Box (tri-planar) projection, and some vehicle materials read a non-render UV
# map. Exported as-is, those surfaces fall back to whatever UV happens to exist (often none), which
# scrambles walls, floors and fabrics. Instead each material's mapping is captured once, its image
# Vector inputs are disconnected (so the exporter writes plain UV0, no texture transform), and every
# mesh using it gets exactly that mapping baked per face corner into a single 'UVMap' layer:
#   Box:  Cycles' svm_node_tex_image_box face selection (dominant object-space normal axis) and its
#         per-axis (u, v) assignment/mirroring; the blend band is approximated by the dominant face.
#   Flat: (x, y) of the mapped vector.
# ----------------------------------------------------------------------------------------------
UV_SPECS = {}
UV_STATS = defaultdict(int)
UV_WARNED = set()


def _mapping_matrix(node):
    """(A, b, normalize) such that Mapping(v) = A @ v + b (then normalised for NORMAL type)."""
    from mathutils import Euler

    def inp(k, default):
        s = node.inputs.get(k)
        if s is None or not s.enabled:
            return Vector(default)
        if s.is_linked:
            UV_STATS["mapping_linked_input"] += 1
        return Vector(s.default_value)

    S = inp("Scale", (1, 1, 1))
    R = Euler(inp("Rotation", (0, 0, 0)), "XYZ").to_matrix()
    L = inp("Location", (0, 0, 0))
    Sm = Matrix.Diagonal(S)
    vt = node.vector_type
    if vt == "POINT":
        return R @ Sm, R @ (Sm @ Vector((0, 0, 0))) + L, False
    if vt == "TEXTURE":
        Si = Matrix.Diagonal(Vector([1.0 / x if abs(x) > 1e-12 else 0.0 for x in S]))
        A = Si @ R.transposed()
        return A, -(A @ L), False
    if vt == "VECTOR":
        return R @ Sm, Vector((0, 0, 0)), False
    Si = Matrix.Diagonal(Vector([1.0 / x if abs(x) > 1e-12 else 0.0 for x in S]))
    return R @ Si, Vector((0, 0, 0)), True


def _image_vector_source(img):
    """Walk an image node's Vector input. Returns (source, arg, mapping_nodes[image->source])."""
    chain = []
    s = img.inputs.get("Vector")
    hops = 0
    while s is not None and s.is_linked and hops < 32:
        hops += 1
        l = s.links[0]
        n, out = l.from_node, l.from_socket
        if n.type == "REROUTE":
            s = n.inputs[0]
            continue
        if n.type == "MAPPING":
            chain.append(n)
            s = n.inputs.get("Vector")
            continue
        if n.type == "TEX_COORD":
            if out.name == "UV":
                return ("uv", None), chain
            if out.name == "Object":
                return ("object", n.object.name if n.object else None), chain
            if out.name == "Generated":
                return ("generated", None), chain
            return ("unsupported", "TEX_COORD:" + out.name), chain
        if n.type == "COMBXYZ":
            # axis swizzle / constant fill: Combine(Separate(v).Y, Separate(v).X, 0) etc.
            sep, A, b = None, Matrix(((0, 0, 0), (0, 0, 0), (0, 0, 0))), Vector((0, 0, 0))
            ok = True
            for row, ci in enumerate(n.inputs[:3]):
                if not ci.is_linked:
                    b[row] = float(ci.default_value)
                    continue
                cl = ci.links[0]
                fn, fo = cl.from_node, cl.from_socket
                while fn.type == "REROUTE" and fn.inputs[0].is_linked:
                    cl = fn.inputs[0].links[0]
                    fn, fo = cl.from_node, cl.from_socket
                if fn.type != "SEPXYZ" or (sep is not None and fn != sep) or fo.name not in ("X", "Y", "Z"):
                    ok = False
                    break
                sep = fn
                A[row]["XYZ".index(fo.name)] = 1.0
            if not ok or sep is None:
                return ("unsupported", "COMBXYZ(non-swizzle)"), chain
            chain.append((A, b, False))
            s = sep.inputs[0]
            continue
        if n.type == "VECT_MATH" and n.operation in ("MULTIPLY", "ADD", "SUBTRACT", "SCALE"):
            a0, a1 = n.inputs[0], n.inputs[1]
            if n.operation == "SCALE":
                k = n.inputs["Scale"]
                if k.is_linked or not a0.is_linked:
                    return ("unsupported", "VECT_MATH:SCALE(linked)"), chain
                chain.append((Matrix.Diagonal(Vector([float(k.default_value)] * 3)), Vector((0, 0, 0)), False))
                s = a0
                continue
            lin, const, first = (a0, a1, True) if a0.is_linked and not a1.is_linked else (a1, a0, False)
            if not lin.is_linked or const.is_linked:
                return ("unsupported", "VECT_MATH:%s(two inputs)" % n.operation), chain
            c = Vector(const.default_value)
            if n.operation == "MULTIPLY":
                chain.append((Matrix.Diagonal(c), Vector((0, 0, 0)), False))
            elif n.operation == "ADD":
                chain.append((Matrix.Identity(3), c, False))
            elif first:  # v - c
                chain.append((Matrix.Identity(3), -c, False))
            else:        # c - v
                chain.append((-Matrix.Identity(3), c, False))
            s = lin
            continue
        if n.type == "UVMAP":
            return ("uv", n.uv_map or None), chain
        if n.type == "NEW_GEOMETRY" and out.name == "Position":
            return ("position", None), chain
        return ("unsupported", n.type), chain
    return ("uv", None), chain


def material_uv_spec(mat):
    """Capture (once) how mat's base texture is mapped, then strip image Vector inputs. None = untextured."""
    if mat is None:
        return None
    if mat.name in UV_SPECS:
        return UV_SPECS[mat.name]
    spec = None
    nt = mat.node_tree
    imgs = [n for n in nt.nodes if n.type == "TEX_IMAGE"] if nt else []
    if imgs:
        bsdf = next((n for n in nt.nodes if n.bl_idname == "ShaderNodeBsdfPrincipled"
                     and n.outputs[0].is_linked), None)
        primary = None
        if bsdf is not None and bsdf.inputs["Base Color"].is_linked:
            fn = bsdf.inputs["Base Color"].links[0].from_node
            primary = fn if fn.type == "TEX_IMAGE" else None
        primary = primary or next((n for n in imgs if any(o.is_linked for o in n.outputs)), imgs[0])

        def describe(img):
            src, chain = _image_vector_source(img)
            maps = [m if isinstance(m, tuple) else _mapping_matrix(m) for m in reversed(chain)]  # source -> image order
            sig = (src, img.projection, tuple((tuple(map(tuple, A)), tuple(b), nz) for A, b, nz in maps))
            return dict(src=src, maps=maps, projection=img.projection, extension=img.extension,
                        blend=float(getattr(img, "projection_blend", 0.0)), sig=sig)

        spec = describe(primary)
        if spec["src"][0] == "unsupported":
            UV_STATS["materials_unsupported_vector"] += 1
            if mat.name not in UV_WARNED:
                UV_WARNED.add(mat.name)
                log("  uv-bake: material %s maps its base texture through %s; keeping render UVs" % (mat.name, spec["src"][1]))
            spec = None
        else:
            for img in imgs:
                if img is not primary and any(o.is_linked for o in img.outputs) and describe(img)["sig"] != spec["sig"]:
                    UV_STATS["images_with_divergent_mapping"] += 1
                    if mat.name not in UV_WARNED:
                        UV_WARNED.add(mat.name)
                        log("  uv-bake: material %s: image %s uses a different mapping than its base colour; "
                            "baking the base-colour mapping" % (mat.name, img.name))
            for img in imgs:
                s = img.inputs.get("Vector")
                if s is not None:
                    for l in list(s.links):
                        nt.links.remove(l)
                img.projection = "FLAT"
            UV_STATS["materials_baked_%s_%s" % (spec["src"][0], spec["projection"].lower())] += 1
    UV_SPECS[mat.name] = spec
    return spec


def bake_texture_coords(me, obj):
    import numpy as np
    n_loops = len(me.loops)
    if n_loops == 0:
        return
    specs = [material_uv_spec(m) for m in me.materials]
    render = next((uv for uv in me.uv_layers if uv.active_render), me.uv_layers[0] if len(me.uv_layers) else None)
    layer_cache = {}

    def layer_uv(name):
        lay = me.uv_layers.get(name) if name else render
        if lay is None:
            if name:
                UV_STATS["missing_named_uv_layer"] += 1
            lay = render
        if lay is None:
            return np.zeros((n_loops, 2), np.float64)
        if lay.name not in layer_cache:
            a = np.empty(n_loops * 2, np.float32)
            lay.data.foreach_get("uv", a)
            layer_cache[lay.name] = a.reshape(-1, 2).astype(np.float64)
        return layer_cache[lay.name]

    out = layer_uv(None).copy()
    if any(s is not None for s in specs):
        nv, npoly = len(me.vertices), len(me.polygons)
        co = np.empty(nv * 3, np.float32)
        me.vertices.foreach_get("co", co)
        co = co.reshape(-1, 3).astype(np.float64)
        lv = np.empty(n_loops, np.int32)
        me.loops.foreach_get("vertex_index", lv)
        ltot = np.empty(npoly, np.int32)
        me.polygons.foreach_get("loop_total", ltot)
        pmat = np.empty(npoly, np.int32)
        me.polygons.foreach_get("material_index", pmat)
        pn = np.empty(npoly * 3, np.float32)
        me.polygons.foreach_get("normal", pn)
        pn = pn.reshape(-1, 3).astype(np.float64)
        lpoly = np.repeat(np.arange(npoly), ltot)
        lmat = pmat[lpoly]
        lco = co[lv]
        mw = np.array(obj.matrix_world, np.float64)
        for mi, spec in enumerate(specs):
            if spec is None:
                continue
            sel = lmat == mi
            if not sel.any():
                continue
            kind, arg = spec["src"]
            if kind == "position":
                v = lco[sel] @ mw[:3, :3].T + mw[:3, 3]
            elif kind == "object":
                v = lco[sel]
                other = bpy.data.objects.get(arg) if arg else None
                if other is not None:
                    m = np.array(other.matrix_world.inverted(), np.float64) @ mw
                    v = v @ m[:3, :3].T + m[:3, 3]
            elif kind == "generated":
                src_me = obj.data if isinstance(getattr(obj, "data", None), bpy.types.Mesh) else me
                tl, ts = np.array(src_me.texspace_location), np.array(src_me.texspace_size)
                ts = np.where(np.abs(ts) < 1e-9, 1.0, ts)
                v = (lco[sel] - (tl - ts)) / (2.0 * ts)
            else:  # uv
                uv = layer_uv(arg)[sel]
                v = np.column_stack([uv, np.zeros(len(uv))])
            for A, b, nz in spec["maps"]:
                v = v @ np.array(A, np.float64).T + np.array(b, np.float64)
                if nz:
                    v = v / np.maximum(np.linalg.norm(v, axis=1, keepdims=True), 1e-12)
            if spec["projection"] == "BOX":
                n = pn[lpoly[sel]]
                ax = np.argmax(np.abs(n), axis=1)
                u = np.where(ax == 0, np.where(n[:, 0] < 0, 1.0 - v[:, 1], v[:, 1]),
                             np.where(ax == 1, np.where(n[:, 1] > 0, 1.0 - v[:, 0], v[:, 0]),
                                      np.where(n[:, 2] > 0, 1.0 - v[:, 1], v[:, 1])))
                w = np.where(ax == 2, v[:, 0], v[:, 2])
                uv = np.column_stack([u, w])
            else:
                if spec["projection"] != "FLAT":
                    UV_STATS["projection_%s_as_flat" % spec["projection"].lower()] += 1
                uv = v[:, :2]
            # Integer shifts keep magnitudes small but are only invisible under Repeat wrapping (even
            # shifts under Mirror). EXTEND/CLIP export as CLAMP_TO_EDGE, so a shift there samples the
            # edge texel row: a u-min of -1e-7 moved Garage_Slab to u 1..2 and streaked the whole floor.
            ext = spec.get("extension", "REPEAT")
            if ext == "REPEAT":
                uv = uv - np.floor(uv.min(axis=0))
            elif ext == "MIRROR":
                uv = uv - 2.0 * np.floor(uv.min(axis=0) / 2.0)
            else:
                UV_STATS["loops_unshifted_clamped"] += int(sel.sum())
            out[sel] = uv
            UV_STATS["loops_baked"] += int(sel.sum())
    for lay in list(me.uv_layers):
        me.uv_layers.remove(lay)
    lay = me.uv_layers.new(name="UVMap")
    lay.data.foreach_set("uv", out.astype(np.float32).ravel())


# ----------------------------------------------------------------------------------------------
# Mesh evaluation / merging / export
# ----------------------------------------------------------------------------------------------
_DEPSGRAPH = None


def depsgraph():
    global _DEPSGRAPH
    if _DEPSGRAPH is None:
        VIEW_LAYER.update()
        _DEPSGRAPH = bpy.context.evaluated_depsgraph_get()
    return _DEPSGRAPH


def invalidate_depsgraph():
    global _DEPSGRAPH
    _DEPSGRAPH = None


def ue_translucent(mat):
    """True when this material ends up translucent in UE: the build routes it to a glass master
    (ue_build_world.glass_material_for: optics, then frosted / smoked / glass / window names unless plainly opaque)
    or its texture alpha stays glTF BLEND. Pool water is SingleLayerWater (opaque blend mode).

    Ray-tracing instance masks are per mesh, not per section: a mesh with any opaque section is traced by Lumen's
    opaque GI / reflection rays, and with ray-traced translucency on, Lumen stops skipping its translucent sections
    (SkipTranslucent = 0) - so glass merged with frames or furniture becomes an opaque black sheet to Lumen (windows
    blocking daylight, the shower glass black in the master-bath mirror). Every exported mesh is therefore split
    into an all-opaque and an all-translucent part (see build_split)."""
    if mat is None:
        return False
    normalise_material(mat)
    n = mat.name
    low = n.lower()
    if low == "pool_water" or ("pool" in low and "water" in low and "line" not in low):
        return False
    if n in TRANSLUCENT or n in SOFT_ALPHA:
        return True
    if n in OPAQUE:
        return False
    if "frosted" in low or "smoked" in low:
        return True
    return any(k in low for k in ("glass", "window", "windshield")) and not GLASS_EXCLUDE_RE.search(n)


def obj_translucency(o):
    """'T' (all faces translucent in UE), 'O' (all opaque) or 'M' (mixed), from the faces' material slots."""
    if o.type != "MESH" or not o.material_slots:
        return "O"
    used = {p.material_index for p in o.data.polygons} if o.data.polygons else {0}
    kinds = {ue_translucent(o.material_slots[i].material) if i < len(o.material_slots) else False for i in used}
    return "M" if len(kinds) > 1 else ("T" if True in kinds else "O")


def eval_mesh(obj, matrix, keep=None):
    """Evaluated mesh copy of obj with `matrix` baked into vertices (None if no faces). keep = 'T' / 'O' keeps only
    the faces whose material is translucent / opaque in UE (ue_translucent)."""
    dg = depsgraph()
    ob_eval = obj.evaluated_get(dg)
    try:
        me = bpy.data.meshes.new_from_object(ob_eval, preserve_all_data_layers=False, depsgraph=dg)
    except RuntimeError:
        return None
    if me is None or len(me.polygons) == 0:
        if me:
            bpy.data.meshes.remove(me)
        return None
    # object-linked material slots
    for i, slot in enumerate(obj.material_slots):
        if i < len(me.materials):
            me.materials[i] = slot.material
        else:
            me.materials.append(slot.material)
    for m in me.materials:
        normalise_material(m)
    # one UV layer named UVMap carrying every material's real texture mapping (see bake_texture_coords)
    bake_texture_coords(me, obj)
    if keep in ("T", "O"):
        want = keep == "T"
        bm = bmesh.new()
        bm.from_mesh(me)
        drop = [f for f in bm.faces if (ue_translucent(me.materials[f.material_index]) if f.material_index < len(me.materials) else False) != want]
        if drop:
            bmesh.ops.delete(bm, geom=drop, context="FACES")
        bm.to_mesh(me)
        bm.free()
        if len(me.polygons) == 0:
            bpy.data.meshes.remove(me)
            return None
    me.transform(matrix)
    if matrix.determinant() < 0:
        me.flip_normals()
    return me


def tris_of(me):
    return sum(len(p.vertices) - 2 for p in me.polygons)


def build_merged_object(name, items):
    """items: list of (obj, matrix) or (obj, matrix, keep). Returns a single joined temp object (identity transform)
    or None."""
    parts = []
    for it in items:
        obj, mtx = it[0], it[1]
        me = eval_mesh(obj, mtx, it[2] if len(it) > 2 else None)
        if me is None:
            continue
        ob = bpy.data.objects.new(f"__p_{name}_{len(parts)}", me)
        TMP_COLL.objects.link(ob)
        parts.append(ob)
    if not parts:
        return None
    target = parts[0]
    if len(parts) > 1:
        with bpy.context.temp_override(active_object=target, selected_editable_objects=parts,
                                       selected_objects=parts, object=target):
            bpy.ops.object.join()
    target.name = name
    target.data.name = name
    return target


def build_split(name, items):
    """(opaque, glass) joined temp objects for items [(obj, matrix)]: the opaque faces as `name`, the faces that are
    translucent in UE as `name`_gl (None when absent). An all-glass group keeps `name` for its glass (no _gl)."""
    kinds = {obj_translucency(o) for o, _m in items}
    if kinds <= {"O"}:
        return build_merged_object(name, items), None
    if kinds <= {"T"}:
        return build_merged_object(name, items), None
    ob = build_merged_object(name, [(o, m, "O") for o, m in items])
    gl = build_merged_object(name + "_gl", [(o, m, "T") for o, m in items])
    if ob is None and gl is not None:
        gl.name = name
        gl.data.name = name
        return gl, None
    return ob, gl


def select_only(objs):
    for o in bpy.context.selected_objects:
        o.select_set(False)
    for o in objs:
        o.select_set(True)


_GLTF_PROPS = None


def export_glb(path, objs):
    global _GLTF_PROPS
    if not objs:
        log("  (nothing to export for)", path)
        return
    select_only(objs)
    if _GLTF_PROPS is None:
        _GLTF_PROPS = set(bpy.ops.export_scene.gltf.get_rna_type().properties.keys())
    kw = dict(filepath=path, export_format="GLB", use_selection=True, export_apply=False, export_yup=True,
              export_texcoords=True, export_normals=True, export_tangents=False, export_materials="EXPORT",
              export_image_format="AUTO", export_cameras=False, export_lights=False, export_extras=False,
              export_animations=False, export_skins=False, export_morph=False, export_attributes=False,
              export_vertex_color="NONE", export_shared_accessors=False, export_import_convert_lighting_mode="SPEC",
              export_jpeg_quality=92)
    kw = {k: v for k, v in kw.items() if k in _GLTF_PROPS}
    bpy.ops.export_scene.gltf(**kw)
    with open(path, "rb") as f:
        head = f.read(20)
        jn = json.loads(f.read(int.from_bytes(head[12:16], "little")).decode("utf-8"))
    stray = [n.get("name", "") for n in jn.get("nodes", []) if n.get("name", "").startswith("__catsim")]
    if stray:
        raise RuntimeError("export helper objects leaked into %s: %s" % (path, stray))
    fix_glb_materials(path)
    log(f"  exported {os.path.relpath(path, OUT)}  objects={len(objs)}  "
        f"tris={sum(tris_of(o.data) for o in objs):,}")


def _principled(mat):
    if mat is None or mat.node_tree is None:
        return None
    nodes = mat.node_tree.nodes
    for n in nodes:
        if n.type == "OUTPUT_MATERIAL" and n.is_active_output and n.inputs["Surface"].is_linked:
            src = n.inputs["Surface"].links[0].from_node
            if src.type == "BSDF_PRINCIPLED":
                return src
    return next((n for n in nodes if n.type == "BSDF_PRINCIPLED"), None)


MATFIX_STATS = defaultdict(int)
LOST_BASE_TEXTURE = set()  # materials whose image Base Color the glTF exporter did not write (fix_glb_materials)


def _base_color_image(mat):
    """True when the material's surface is a Principled BSDF whose Base Color comes from an image texture."""
    p = _principled(mat)
    if p is None or not p.inputs["Base Color"].is_linked:
        return False
    out = next((n for n in mat.node_tree.nodes if n.type == "OUTPUT_MATERIAL" and n.is_active_output), None)
    if out is None or not out.inputs["Surface"].is_linked or out.inputs["Surface"].links[0].from_node != p:
        return False
    seen, stack = set(), [p.inputs["Base Color"].links[0].from_node]
    while stack:
        n = stack.pop()
        if n in seen:
            continue
        seen.add(n)
        if n.type == "TEX_IMAGE" and n.image is not None:
            return True
        stack.extend(i.links[0].from_node for i in n.inputs if i.is_linked)
    return False


def fix_glb_materials(path):
    """Correct two Blender glTF exporter losses in place (idempotent, marked in asset.extras):
      * KHR_materials_sheen: the exporter writes sheenColor = Sheen Tint and ignores Sheen Weight; Principled v2
        sheen is weight x tint, so the colour factor is scaled by the weight (else UE Cloth fuzz is ~3x too strong).
      * KHR_materials_clearcoat with no clearcoatFactor (coat weight 0) is dropped - Interchange otherwise picks the
        ClearCoat shading model for it and discards the material's sheen."""
    with open(path, "rb") as f:
        data = f.read()
    jlen, jtype = struct.unpack_from("<II", data, 12)
    if jtype != 0x4E4F534A:
        return
    j = json.loads(data[20:20 + jlen].decode("utf-8"))
    extras = j.setdefault("asset", {}).setdefault("extras", {})
    if extras.get("catsim_matfix"):
        return  # every export rewrites the GLB, so a marker means this exact file was already fixed
    for m in j.get("materials", []):
        name = m.get("name", "")
        pbr = m.setdefault("pbrMetallicRoughness", {})
        # Release guard: the glTF exporter's material reading changes between Blender releases (5.2 flattens
        # the tree for EEVEE), and a material it cannot read is written untextured without any message. Every
        # material reaching here was normalised to a plain Principled BSDF, so a lost image Base Color is a bug.
        if "baseColorTexture" not in pbr and name not in LOST_BASE_TEXTURE \
                and _base_color_image(bpy.data.materials.get(name)):
            LOST_BASE_TEXTURE.add(name)
            log("  WARN base colour texture lost by the glTF exporter (Blender %s): %s in %s"
                % (bpy.app.version_string, name, os.path.basename(path)))
        tint = BASE_TINT.get(name)
        if tint is not None and "baseColorTexture" in pbr:
            f = pbr.get("baseColorFactor", [1.0, 1.0, 1.0, 1.0])
            pbr["baseColorFactor"] = [f[0] * tint[0], f[1] * tint[1], f[2] * tint[2], f[3]]
            MATFIX_STATS["base_tint"] += 1
        fix = ALPHA_FIX.get(name)
        if fix and m.get("alphaMode") == "BLEND":
            if fix == "MASK":
                m["alphaMode"], m["alphaCutoff"] = "MASK", 0.5
            else:
                m.pop("alphaMode")
            MATFIX_STATS["alpha_" + fix.lower()] += 1
        ext = m.get("extensions", {})
        cc = ext.get("KHR_materials_clearcoat")
        if cc is not None and not cc.get("clearcoatFactor") and "clearcoatTexture" not in cc:
            del ext["KHR_materials_clearcoat"]
            MATFIX_STATS["clearcoat_dropped"] += 1
        sh = ext.get("KHR_materials_sheen")
        p = _principled(bpy.data.materials.get(m.get("name", ""))) if sh is not None else None
        if p is not None and "Sheen Weight" in p.inputs:
            w = p.inputs["Sheen Weight"]
            if not w.is_linked and 0.0 < w.default_value < 1.0:
                sh["sheenColorFactor"] = [c * w.default_value for c in sh.get("sheenColorFactor", [1.0, 1.0, 1.0])]
                MATFIX_STATS["sheen_weighted"] += 1
        if not ext:
            m.pop("extensions", None)
    used = set()
    for m in j.get("materials", []):
        used |= set(m.get("extensions", {}))
    if "KHR_materials_clearcoat" not in used:
        for key in ("extensionsUsed", "extensionsRequired"):
            kept = [e for e in j.get(key, []) if e != "KHR_materials_clearcoat"]
            if kept:
                j[key] = kept
            else:
                j.pop(key, None)
    extras["catsim_matfix"] = 1
    js = json.dumps(j, separators=(",", ":")).encode("utf-8")
    js += b" " * (-len(js) % 4)
    rest = data[20 + jlen:]
    with open(path, "wb") as f:
        f.write(struct.pack("<III", 0x46546C67, 2, 20 + len(js) + len(rest)))
        f.write(struct.pack("<II", len(js), 0x4E4F534A))
        f.write(js)
        f.write(rest)


def free_objects(objs):
    for o in objs:
        me = o.data
        bpy.data.objects.remove(o)
        if me and me.users == 0:
            bpy.data.meshes.remove(me)


# ----------------------------------------------------------------------------------------------
# Door definitions (Hero House 7931)
# ----------------------------------------------------------------------------------------------
INTERIOR_DOORS = {
    # id: (leaf object, jamb-head object, extra world-space attachment regex)
    "Door_1F_Office": ("Door_1F_Office_leaf", "Door_1F_Office_jh", None),
    "Door_1F_JackJill": ("Door_1F_JackJill_leaf", "Door_1F_JackJill_jh", None),
    "Door_1F_Bath": ("Door_1F_Bath_leaf", "Door_1F_Bath_jh", None),
    "Door_1F_GarageFire": ("Door_1F_GarageFire_leaf", "Door_1F_GarageFire_jh", None),
    "Door_1F_CoatLouver": ("Door_1F_CoatLouver_leaf", "Door_1F_CoatLouver_jh", r"^CoatDoor_"),
    "Door_2F_Kid2_Sofia": ("Door_2F_Kid2_Sofia_leaf", "Door_2F_Kid2_Sofia_jh", None),
    "Door_2F_Kid1_Jonah": ("Door_2F_Kid1_Jonah_leaf", "Door_2F_Kid1_Jonah_jh", None),
    "Door_2F_HallBath": ("Door_2F_HallBath_leaf", "Door_2F_HallBath_jh", None),
    "Door_2F_MasterDouble_L": ("Door_2F_MasterDouble_leafL", "Door_2F_MasterDouble_jh", None),
    "Door_2F_MasterDouble_R": ("Door_2F_MasterDouble_leafR", "Door_2F_MasterDouble_jh", None),
    "Door_2F_MasterBath": ("Door_2F_MasterBath_leaf", "Door_2F_MasterBath_jh", None),
}

# World-space (closed) exterior doors: parts regex, hinge (Blender m), extent direction (unit, closed), open side
EXTERIOR_HINGED = {
    "DF1_FrontDouble_L": dict(parts=r"^DF1_(ExtSlab_0|IntSlab_0|PanE_0_|PanI_0_|Knob_4\.35|Peep_0|Deadbolt)",
                              hinge=(3.72, 3.75, 0.10), extent=(1, 0), open_side=(0, 1), label="Front Doors (left)"),
    "DF1_FrontDouble_R": dict(parts=r"^DF1_(ExtSlab_1|IntSlab_1|PanE_1_|PanI_1_|Knob_4\.49|Peep_1|CenterAstragal)",
                              hinge=(5.12, 3.75, 0.10), extent=(-1, 0), open_side=(0, 1), label="Front Doors (right)"),
    "GarageSideDoor": dict(parts=r"^(DR1_(Slab|Knob)|GarageSideDoor_(Slab|Glass|Knob|Cardboard|Closer))",
                           hinge=(12.10, 6.00, 0.02), extent=(0, -1), open_side=(-1, 0), label="Garage Side Door"),
    "SideGate": dict(parts=r"^SideGate_(Plank_|Rail|Stile|DiagBrace|LatchBar|Hinge|SpringCloser)",
                     hinge=(12.25, 4.79, 0.04), extent=(1, 0), open_side=(0, 1), label="Side Gate"),
}

SLIDING = {
    # id: parts regex, slide direction (Blender unit vector), travel (m)
    "DB1_PatioSlider": dict(parts=r"^DB1_PatioSlider_(s2_|hdl_(esc|pull|latch))", dir=(-1, 0, 0), travel=1.12,
                            label="Patio Slider"),
    "HallBath_ShowerPane_0": dict(parts=r"^HallBath_GlassPane_0$", dir=(0, 1, 0), travel=0.62, label="Shower Door"),
    "HallBath_ShowerPane_1": dict(parts=r"^HallBath_GlassPane_1$", dir=(0, -1, 0), travel=0.62, label="Shower Door"),
    "Kid2_Closet_1": dict(parts=r"^Kid2_ClosetDoor1$", dir=(0, 1, 0), travel=0.42, label="Closet Slider"),
    "Kid2_Closet_2": dict(parts=r"^Kid2_ClosetDoor2$", dir=(0, -1, 0), travel=0.42, label="Closet Slider"),
    "Master_Closet_A1": dict(parts=r"^Master_ClosetDoor1_8\.3$", dir=(0, 1, 0), travel=1.0, label="Closet Slider"),
    "Master_Closet_A2": dict(parts=r"^Master_ClosetDoor2_8\.3$", dir=(0, -1, 0), travel=1.0, label="Closet Slider"),
    "Master_Closet_B1": dict(parts=r"^Master_ClosetDoor1_10\.7$", dir=(0, 1, 0), travel=1.0, label="Closet Slider"),
    "Master_Closet_B2": dict(parts=r"^Master_ClosetDoor2_10\.7$", dir=(0, -1, 0), travel=1.0, label="Closet Slider"),
}

OVERHEAD = {
    "DF2_GarageDoor": dict(parts=r"^DF2_(Sec_|Emb_|Scallop|JointSeal|Top_)", pivot_z=2.10, label="Garage Door"),
}


def yaw_deg(v):
    return math.degrees(math.atan2(v[1], v[0]))


def norm_angle(a):
    while a > 180:
        a -= 360
    while a < -180:
        a += 360
    return a


def export_doors(geo):
    by_name = {o.name: o for o in geo}
    used = set()
    door_objs = []
    manifest = []

    def collect(regex):
        r = re.compile(regex)
        return [o for o in geo if r.search(o.name) and o.name not in used]

    # Interior hinged doors: pivot = leaf origin, closed direction from jamb head
    for did, (leaf_name, jh_name, extra_re) in INTERIOR_DOORS.items():
        leaf = by_name.get(leaf_name)
        jh = by_name.get(jh_name)
        if leaf is None:
            log("  WARN missing door leaf", leaf_name)
            continue
        hinge = leaf.matrix_world.translation.copy()
        hinge.z = world_bbox(leaf)[0].z
        parts = [leaf] + [o for o in geo if o.parent == leaf or (o.parent and o.parent.parent == leaf)]
        if extra_re:
            parts += collect(extra_re)
        parts = [p for p in dict.fromkeys(parts) if p.name not in used]
        # current extent direction (centroid of leaf relative to hinge)
        mn, mx = world_bbox(leaf)
        c = (mn + mx) * 0.5
        cur = Vector((c.x - hinge.x, c.y - hinge.y))
        cur.normalize()
        if jh:
            jmn, jmx = world_bbox(jh)
            jc = (jmn + jmx) * 0.5
            d = jmx - jmn
            axis = Vector((1, 0)) if d.x > d.y else Vector((0, 1))
            to_c = Vector((jc.x - hinge.x, jc.y - hinge.y))
            closed = axis * (1 if to_c.dot(axis) >= 0 else -1)
        else:
            closed = cur
        closed_yaw = yaw_deg(closed)
        cur_yaw = yaw_deg(cur)
        open_angle = norm_angle(cur_yaw - closed_yaw)
        # transform parts from current pose into door-local closed frame (+X = extent from hinge)
        to_local = Matrix.Rotation(math.radians(-cur_yaw), 4, "Z") @ Matrix.Translation(-hinge)
        name = f"DR_{did}"
        ob, gl = build_split(name, [(p, to_local @ p.matrix_world) for p in parts])
        if ob is None:
            continue
        if gl is not None:
            door_objs.append(gl)
        used.update(p.name for p in parts)
        width = max(v.co.x for v in ob.data.vertices)
        height = max(v.co.z for v in ob.data.vertices)
        door_objs.append(ob)
        manifest.append(dict(id=did, type="HINGED", mesh=name, glass_mesh=gl.name if gl else None, label=did.replace("_", " "),
                             pivot_b=[round(x, 4) for x in hinge], pivot_ue=b2ue_pos(hinge),
                             closed_yaw_b=round(closed_yaw, 3), closed_yaw_ue=round(yaw_b2ue(closed_yaw), 3),
                             initial_open_b=round(open_angle, 2), initial_open_ue=round(-open_angle, 2),
                             open_angle_max=85.0, width_cm=round(width * 100, 2), height_cm=round(height * 100, 2),
                             parts=len(parts)))

    for did, d in EXTERIOR_HINGED.items():
        parts = collect(d["parts"])
        if not parts:
            log("  WARN no parts for", did)
            continue
        hinge = Vector(d["hinge"])
        closed_yaw = yaw_deg(d["extent"])
        to_local = Matrix.Rotation(math.radians(-closed_yaw), 4, "Z") @ Matrix.Translation(-hinge)
        name = f"DR_{did}"
        ob, gl = build_split(name, [(p, to_local @ p.matrix_world) for p in parts])
        if ob is None:
            continue
        if gl is not None:
            door_objs.append(gl)
        used.update(p.name for p in parts)
        # preferred open sign: which rotation sense moves the leaf toward open_side
        ext = Vector(d["extent"])
        side = Vector(d["open_side"])
        sign_b = 1 if (ext.x * side.y - ext.y * side.x) > 0 else -1  # +CCW in Blender
        door_objs.append(ob)
        manifest.append(dict(id=did, type="HINGED", mesh=name, glass_mesh=gl.name if gl else None, label=d["label"],
                             pivot_b=list(d["hinge"]), pivot_ue=b2ue_pos(hinge),
                             closed_yaw_b=round(closed_yaw, 3), closed_yaw_ue=round(yaw_b2ue(closed_yaw), 3),
                             initial_open_b=0.0, initial_open_ue=0.0, preferred_open_sign_ue=-sign_b,
                             open_angle_max=88.0 if did.startswith("DF1") else 85.0,
                             width_cm=round(max(v.co.x for v in ob.data.vertices) * 100, 2),
                             height_cm=round(max(v.co.z for v in ob.data.vertices) * 100, 2), parts=len(parts)))

    for did, d in SLIDING.items():
        parts = collect(d["parts"])
        if not parts:
            log("  WARN no parts for", did)
            continue
        mn, mx = union_bbox(parts)
        origin = Vector(((mn.x + mx.x) * 0.5, (mn.y + mx.y) * 0.5, mn.z))
        name = f"DR_{did}"
        ob, gl = build_split(name, [(p, Matrix.Translation(-origin) @ p.matrix_world) for p in parts])
        if ob is None:
            continue
        if gl is not None:
            door_objs.append(gl)
        used.update(p.name for p in parts)
        door_objs.append(ob)
        manifest.append(dict(id=did, type="SLIDING", mesh=name, glass_mesh=gl.name if gl else None, label=d["label"], pivot_b=[round(x, 4) for x in origin],
                             pivot_ue=b2ue_pos(origin), closed_yaw_ue=0.0, slide_dir_ue=b2ue_dir(d["dir"]),
                             travel_cm=round(d["travel"] * 100, 2), initial_open_b=0.0, parts=len(parts)))

    for did, d in OVERHEAD.items():
        parts = collect(d["parts"])
        if not parts:
            continue
        mn, mx = union_bbox(parts)
        pivot = Vector(((mn.x + mx.x) * 0.5, mx.y, d["pivot_z"]))
        name = f"DR_{did}"
        ob, gl = build_split(name, [(p, Matrix.Translation(-pivot) @ p.matrix_world) for p in parts])
        if ob is None:
            continue
        if gl is not None:
            door_objs.append(gl)
        used.update(p.name for p in parts)
        door_objs.append(ob)
        manifest.append(dict(id=did, type="OVERHEAD", mesh=name, glass_mesh=gl.name if gl else None, label=d["label"], pivot_b=[round(x, 4) for x in pivot],
                             pivot_ue=b2ue_pos(pivot), closed_yaw_ue=0.0, open_angle_max=88.0,
                             inward_dir_ue=b2ue_dir((0, 1, 0)), initial_open_b=0.0, parts=len(parts),
                             width_cm=round((mx.x - mn.x) * 100, 2), height_cm=round((d["pivot_z"] - mn.z) * 100, 2)))

    if "doors" in OPT["steps"]:
        export_glb(os.path.join(OUT, "Doors", "doors_hero.glb"), door_objs)
        write_json("doors_manifest.json", dict(units="UE cm; yaw degrees about +Z (UE left-handed)", doors=manifest))
    free_objects(door_objs)
    return used


# ----------------------------------------------------------------------------------------------
# Swattable props
# ----------------------------------------------------------------------------------------------
PROP_WORDS = {
    "pillow": "pillow pillows cushion cushions throw pil",
    "plush": "plush plushie plushies plushy blahaj morty pochita monkey teddy stuffed bunny",
    "remote": "remote remotes controller controllers gamepad phone iphone mouse airpods earbuds",
    "figurine": "fig figs figure figurine figurines statue lego funko nendo collectible toy toys",
    "glass": "glass glasses cup cups mug mugs tumbler tumblers teacup wineglass wine",
    "bowl": "bowl bowls plate plates spoon spoons dish dishes snapware tub jar jars vase vases pot",
    "bottle": "bottle bottles soap pump shampoo lotion toothpaste toothbrush cerave serum spray perfume cologne "
              "deodorant cream oil pepper spice spices shaker shakers salt grinder mill dispenser",
    "box": "tissue tissues napkin napkins box boxes carton tin",
    "book": "book books manga novel magazine notebook sketchbook journal",
    "basket": "basket baskets bin bins",
    "fruit": "fruit fruits apple apples oranges lemon lemons limes banana bananas avocado pear pears onion onions",
    "shoe": "sneaker sneakers shoe shoes slipper slippers",
    "gadget": "hourglass candle candles clock speaker headphone headphones homepod nest alexa echo hairdryer brush comb",
}
PROP_WORD_CAT = {w: c for c, ws in PROP_WORDS.items() for w in ws.split()}
PROP_EXCLUDE_WORDS = set((
    "wall cab cabinet cabinets drawer door window trim rail stair stairs floor ceiling light lamp sconce switch "
    "outlet vent hinge canvas fb fl fr ft shelf bookcase bookshelf frame mirror curtain rod tv monitor desk table "
    "counter countertop sink faucet toilet shower bed mattress headboard chair stool rug fan hvac pool pergola bbq "
    "smoker griddle shed fence gate ledger beam post plaque sign art print poster vacuum dock litter tree famcat "
    "rattan roborock guitar gtr bass amp keyboard piano bike telescope workbench bench washer dryer fridge range "
    "oven microwave dishwasher hood elliptical closet hamper plant leaf petiole stem frond shrub palm hedge soil "
    "mulch rock stone paver bathtub").split())


PROP_STRONG_VETO = set((
    "toilet chandelier switch faucet spout lamp light lantern chair keyboard rack grill smoker bbq elec meter rheem "
    "shed ellip elliptical pc mon monitor fp door bolster brk wall clamp hook latch fountain headset ring dovetail "
    "tilt seat panel deck foot rib arm hinge vent outlet sconce curtain rod mirror frame canvas window tv trim stair "
    "rail post beam ledger fan dock litter roborock vacuum guitar gtr bike telescope pull brand stb stt stl str pan "
    "loupe").split())


def name_words(n):
    n = n.split(".")[0]
    n = re.sub(r"([a-z])([A-Z])", r"\1 \2", n)
    n = re.sub(r"([A-Z]+)([A-Z][a-z])", r"\1 \2", n)
    return [w for w in re.split(r"[^A-Za-z]+", n.lower()) if w]


def classify_prop_name(n):
    """(category, ok) using word tokens; exclusion words *after* the keyword veto the match."""
    ws = name_words(n)
    inc = next(((i, PROP_WORD_CAT[w]) for i, w in enumerate(ws) if w in PROP_WORD_CAT), None)
    if inc is None:
        return None, False
    last_ex = max((i for i, w in enumerate(ws) if w in PROP_EXCLUDE_WORDS), default=-1)
    return inc[1], last_ex < inc[0]


PROP_MASS = dict(figurine=0.12, remote=0.12, glass=0.22, bowl=0.22, bottle=0.25, box=0.18, pillow=0.35,
                 plush=0.30, book=0.80, basket=0.80, fruit=0.18, gadget=0.30, shoe=0.30)


PROP_CAT_RANK = ["figurine", "glass", "remote", "pillow", "plush", "bowl", "bottle", "book", "fruit", "gadget",
                 "shoe", "box", "basket"]
PROP_ZONE_RANK = ["04_Downstairs_Interior", "08_Kid_Bedroom1", "09_Kid_Bedroom2", "07_Master_Suite",
                  "06_Upstairs_Hall_And_Bath", "02_Yard_Pool_And_Landscaping", "05_Garage_Interior"]
MAX_PROPS = 250


def _common_prefix_len(a, b):
    n = 0
    for x, y in zip(a, b):
        if x != y:
            break
        n += 1
    return n


def smooth_with_creases(me, crease_deg=35.0):
    """After collapse decimation: discard the interpolated custom normals and rebuild smooth shading with sharp
    edges only at real creases (> crease_deg), so curved metal / glass panels shade as one continuous surface."""
    if me.has_custom_normals:
        for a in list(me.attributes):
            if a.name == "custom_normal":
                me.attributes.remove(a)
                break
        else:
            try:
                me.free_normals_split()
            except AttributeError:
                pass
    me.shade_smooth()
    me.set_sharp_from_angle(angle=math.radians(crease_deg))


def decimate_to(ob, max_tris):
    t = tris_of(ob.data)
    if t <= max_tris:
        return
    mod = ob.modifiers.new("dec", "DECIMATE")
    mod.ratio = max(0.01, max_tris / t)
    mod.use_collapse_triangulate = True
    with bpy.context.temp_override(active_object=ob, object=ob, selected_editable_objects=[ob]):
        bpy.ops.object.modifier_apply(modifier=mod.name)


def export_props(geo, excluded):
    small = []
    for o in geo:
        z = obj_zone(o)
        if z not in HERO_ZONES or z == "03_House_Shell_And_Roof" or o.name in excluded or BLADES_RE.search(o.name):
            continue
        mn, mx = world_bbox(o)
        if max(mx - mn) > 0.65:
            continue
        root = o.get("_inst_root")
        nm = root or o.name
        cat, ok = classify_prop_name(nm)
        if cat is None and root is None:
            cat, ok = classify_prop_name(o.name)
        ws = set(name_words(nm))
        small.append(dict(o=o, name=nm, root=root, cat=cat if ok else None, veto=bool(ws & PROP_STRONG_VETO),
                          mn=mn, mx=mx, zone=z, first=nm.split("_")[0]))
    parent = list(range(len(small)))

    def find(i):
        while parent[i] != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i

    buckets = defaultdict(list)
    for i, c in enumerate(small):
        buckets[(c["zone"], c["first"])].append(i)
    eps = 0.003
    for idx in buckets.values():
        for a in range(len(idx)):
            ca = small[idx[a]]
            for b in range(a + 1, len(idx)):
                cb = small[idx[b]]
                if ca["root"] or cb["root"]:
                    if ca["root"] != cb["root"]:
                        continue
                elif _common_prefix_len(ca["name"], cb["name"]) < len(ca["first"]) + 4:
                    continue
                if all(ca["mn"][k] - eps <= cb["mx"][k] and cb["mn"][k] - eps <= ca["mx"][k] for k in range(3)):
                    parent[find(idx[a])] = find(idx[b])
    groups = defaultdict(list)
    for i in range(len(small)):
        groups[find(i)].append(small[i])

    accepted = []
    for g in groups.values():
        cats = [c["cat"] for c in g if c["cat"]]
        if not cats or any(c["veto"] for c in g):
            continue
        objs = [c["o"] for c in g]
        mn, mx = union_bbox(objs)
        dims = mx - mn
        if max(dims) > 0.65 or max(dims) < 0.03:
            continue
        cat = max(set(cats), key=cats.count)
        key = min((c["name"] for c in g if c["cat"]), key=len)
        accepted.append(dict(objs=objs, cat=cat, zone=g[0]["zone"], key=key, mn=mn, mx=mx))
    accepted.sort(key=lambda a: (PROP_CAT_RANK.index(a["cat"]) if a["cat"] in PROP_CAT_RANK else 99,
                                 PROP_ZONE_RANK.index(a["zone"]) if a["zone"] in PROP_ZONE_RANK else 99, a["key"]))
    log(f"  prop groups accepted: {len(accepted)} (cap {MAX_PROPS}) from {len(small)} small objects")
    accepted = accepted[:MAX_PROPS]

    props_by_zone = defaultdict(list)
    seen = defaultdict(int)
    for a in accepted:
        base = re.sub(r"[^A-Za-z0-9_]", "_", a["key"])[:48]
        seen[base] += 1
        pid = base if seen[base] == 1 else f"{base}_{seen[base]}"
        props_by_zone[a["zone"]].append((pid, a))

    manifest = []
    used = set()
    for zone, lst in props_by_zone.items():
        objs_out = []
        for pid, a in lst:
            center = (a["mn"] + a["mx"]) * 0.5
            dims = a["mx"] - a["mn"]
            name = f"PR_{pid}"
            ob, gl = build_split(name, [(o, Matrix.Translation(-center) @ o.matrix_world) for o in a["objs"]])
            if ob is None:
                continue
            decimate_to(ob, 1500 if a["cat"] == "book" else 30000)
            used.update(o.name for o in a["objs"])
            objs_out.append(ob)
            if gl is not None:
                objs_out.append(gl)
            manifest.append(dict(id=pid, mesh=name, glass_mesh=gl.name if gl else None, zone=HERO_ZONES[zone], category=a["cat"],
                                 mass_kg=PROP_MASS.get(a["cat"], 0.2), center_b=[round(x, 4) for x in center],
                                 center_ue=b2ue_pos(center), size_cm=[round(d * 100, 2) for d in dims],
                                 tris=tris_of(ob.data), parts=len(a["objs"]),
                                 sources=[o.name for o in a["objs"]][:8]))
        if "props" in OPT["steps"]:
            export_glb(os.path.join(OUT, "Props", f"props_{HERO_ZONES[zone]}.glb"), objs_out)
        free_objects(objs_out)
    if "props" in OPT["steps"]:
        write_json("props_manifest.json", dict(units="UE cm, kg", count=len(manifest), props=manifest))
    return used


# ----------------------------------------------------------------------------------------------
# Hero static architecture / furniture
# ----------------------------------------------------------------------------------------------
def chunk_key(o, cell):
    mn, mx = world_bbox(o)
    c = (mn + mx) * 0.5
    return (math.floor(c.x / cell), math.floor(c.y / cell))


def touch_groups(objs, eps=0.02):
    """Split one grid cell into connected groups of objects whose world bboxes touch (within eps metres).

    A grid cell alone merged whatever shared 2 m of floor plan, walls notwithstanding: HS_downstairs_53_55 joined the
    foyer's litter robot and rattan cat tree with the kitchen range and counters behind the 12 cm stair wall. Lumen
    builds one set of surface-cache cards per mesh, so the foyer-side hits sampled card texels of the sky-lit kitchen
    side - the cyan halo on the foyer wall (gone with that one mesh hidden: +1.61 -> +0.01 EV vs Cycles sky-only).
    Objects of one asset touch each other; objects in different rooms are separated by the wall's thickness."""
    boxes = [world_bbox(o) for o in objs]
    root = list(range(len(objs)))

    def find(i):
        while root[i] != i:
            root[i] = root[root[i]]
            i = root[i]
        return i

    for i in range(len(objs)):
        a0, a1 = boxes[i]
        for j in range(i + 1, len(objs)):
            b0, b1 = boxes[j]
            if all(a0[k] <= b1[k] + eps and b0[k] <= a1[k] + eps for k in range(3)):
                root[find(i)] = find(j)
    groups = defaultdict(list)
    for i, o in enumerate(objs):
        groups[find(i)].append(o)
    return sorted(groups.values(), key=lambda g: min(o.name for o in g))


def export_hero(geo, excluded):
    layout = []
    glass = []
    by_zone = defaultdict(list)
    for o in geo:
        z = obj_zone(o)
        if z not in HERO_ZONES or o.name in excluded or BLADES_RE.search(o.name):
            continue
        # by UE translucency (ue_translucent), faces split for mixed objects: an opaque section anywhere in a
        # glass chunk put every window into Lumen's opaque ray mask (the LitterRobot OLED / phone screens / olive-oil
        # labels named "glass" were opaque materials in the glass chunks)
        k = obj_translucency(o)
        if k in ("T", "M"):
            glass.append(o)
        if k in ("O", "M"):
            by_zone[z].append(o)
    shell_bbox = None
    for z, objs in by_zone.items():
        # Lumen's surface cache gives each mesh at most 32 cards: a 4 m chunk of ~480 merged objects left large
        # holes (black floor patches in r.Lumen.Visualize 13), which drops the multi-bounce light of interiors.
        # Large architectural pieces (> 3 m: slabs, walls, ceilings) get their own mesh, the rest 2 m cells.
        yard = z == "02_Yard_Pool_And_Landscaping"
        cell = 8.0 if yard else 2.0
        chunks = defaultdict(list)
        big = []
        for o in objs:
            mn, mx = world_bbox(o)
            if not yard and max(mx - mn) > 3.0:
                big.append(o)
            else:
                chunks[chunk_key(o, cell)].append(o)
        groups = [(f"HS_{HERO_ZONES[z]}_{cx + 50:02d}_{cy + 50:02d}_{gi:02d}", g) for (cx, cy), lst in sorted(chunks.items())
                  for gi, g in enumerate(touch_groups(lst))]
        groups += [(f"HS_{HERO_ZONES[z]}_L{i:03d}", [o]) for i, o in enumerate(sorted(big, key=lambda o: o.name))]
        out = []
        for name, lst in groups:
            ob = build_merged_object(name, [(o, o.matrix_world, "O") for o in lst])
            if ob is None:
                continue
            out.append(ob)
            mn, mx = union_bbox([ob])
            layout.append(dict(mesh=name, zone=HERO_ZONES[z], collision="ComplexAsSimple", glass=False,
                               tris=tris_of(ob.data), objects=len(lst), bbox_min_ue=b2ue_pos(mn),
                               bbox_max_ue=b2ue_pos(mx)))
            if z == "03_House_Shell_And_Roof":
                shell_bbox = (mn, mx) if shell_bbox is None else (
                    Vector([min(shell_bbox[0][i], mn[i]) for i in range(3)]),
                    Vector([max(shell_bbox[1][i], mx[i]) for i in range(3)]))
        export_glb(os.path.join(OUT, "Hero", f"hero_{HERO_ZONES[z]}.glb"), out)
        free_objects(out)
    gl = []
    chunks = defaultdict(list)
    for o in glass:
        chunks[chunk_key(o, 6.0)].append(o)
    for (cx, cy), lst in sorted(chunks.items()):
        name = f"HG_glass_{cx + 50:02d}_{cy + 50:02d}"
        ob = build_merged_object(name, [(o, o.matrix_world, "T") for o in lst])
        if ob:
            gl.append(ob)
            mn, mx = union_bbox([ob])
            layout.append(dict(mesh=name, zone="glass", collision="ComplexAsSimple", glass=True,
                               tris=tris_of(ob.data), objects=len(lst), bbox_min_ue=b2ue_pos(mn),
                               bbox_max_ue=b2ue_pos(mx)))
    export_glb(os.path.join(OUT, "Hero", "hero_glass.glb"), gl)
    free_objects(gl)
    # UE-space bbox: note the Y flip swaps min/max
    sb = None
    if shell_bbox:
        a, b = b2ue_pos(shell_bbox[0]), b2ue_pos(shell_bbox[1])
        sb = dict(min=[min(a[i], b[i]) for i in range(3)], max=[max(a[i], b[i]) for i in range(3)])
    return layout, sb


# ----------------------------------------------------------------------------------------------
# Neighbourhood: merged chunks + de-duplicated ISM meshes + vehicle / template classes
# ----------------------------------------------------------------------------------------------
def is_body_paint(name):
    """Body-paint slot of a vehicle class (gets the per-instance colour). Template collections suffix every material
    with '_paint_<hex>', so that suffix is stripped first; trim such as 'Rim paint' / 'Black Paint Bumpy' is excluded."""
    base = re.sub(r"_paint_[0-9A-Fa-f]{6}$", "", name)
    return re.search(r"car\s*paint", base, re.I) is not None


def export_instances(geo, vehicle_instances, template_instances):
    # Disable bevel modifiers on neighbourhood objects (in memory) to keep the BVH lean
    nb = [o for o in geo if obj_zone(o) == NEIGHBOR_COLLECTION and not BLADES_RE.search(o.name)]
    for o in nb:
        for m in o.modifiers:
            if m.type == "BEVEL":
                m.show_viewport = False
    invalidate_depsgraph()

    users = defaultdict(list)
    for o in nb:
        if o.type == "MESH":
            users[o.data.name].append(o)
    shared = {k: v for k, v in users.items() if len(v) >= 2}
    shared_objs = set(o.name for v in shared.values() for o in v)
    unique = [o for o in nb if o.name not in shared_objs]

    layout_chunks = []
    cell = 40.0
    chunks = defaultdict(list)
    for o in unique:
        chunks[chunk_key(o, cell)].append(o)
    group = []
    gi = 0
    for (cx, cy), lst in sorted(chunks.items()):
        name = f"NB_chunk_{cx + 50:02d}_{cy + 50:02d}"
        ob, gl = build_split(name, [(o, o.matrix_world) for o in lst])
        if ob is None:
            continue
        for part in (ob, gl):
            if part is None:
                continue
            mn, mx = union_bbox([part])
            layout_chunks.append(dict(mesh=part.name, collision="ComplexAsSimple", tris=tris_of(part.data), objects=len(lst),
                                      bbox_min_ue=b2ue_pos(mn), bbox_max_ue=b2ue_pos(mx)))
            group.append(part)
        if len(group) >= 8:
            export_glb(os.path.join(OUT, "Instances", f"nb_chunks_{gi:02d}.glb"), group)
            free_objects(group)
            group = []
            gi += 1
    if group:
        export_glb(os.path.join(OUT, "Instances", f"nb_chunks_{gi:02d}.glb"), group)
        free_objects(group)

    # de-duplicated shared meshes (local space)
    ism = []
    inst_objs = []
    for i, (mname, lst) in enumerate(sorted(shared.items())):
        src = lst[0]
        safe = re.sub(r"[^A-Za-z0-9_]", "_", mname)[:40]
        name = f"NI_{i:04d}_{safe}"
        ob = build_merged_object(name, [(src, Matrix.Identity(4))])
        if ob is None:
            continue
        inst_objs.append(ob)
        ism.append(dict(mesh=name, source_mesh=mname, tris=tris_of(ob.data), collision="ComplexAsSimple",
                        instances=[b2ue_transform(o.matrix_world) for o in lst]))
    export_glb(os.path.join(OUT, "Instances", "nb_instanced.glb"), inst_objs)
    free_objects(inst_objs)

    # vehicle + template classes
    classes = defaultdict(list)
    for e in vehicle_instances:
        tpl = e.instance_collection.name
        m = re.match(r"^(.*)_([0-9A-Fa-f]{6})$", tpl)
        cls, hexcol = (m.group(1), m.group(2)) if m else (tpl, None)
        cls = cls.replace("_paint", "")
        classes[cls].append((e, hexcol))
    tpl_classes = defaultdict(list)
    for e in template_instances:
        tpl_classes[e.instance_collection.name].append(e)

    veh_manifest = []
    veh_objs = []
    for cls, lst in sorted(classes.items()):
        e0 = lst[0][0]
        coll = e0.instance_collection
        base = Matrix.Translation(-coll.instance_offset)
        items = [(o, base @ o.matrix_world) for o in coll.all_objects if o.type in ("MESH", "CURVE", "FONT")]
        # template objects are not in the view layer: link temporarily for evaluation
        linked = []
        for o, _ in items:
            if o.name not in TMP_COLL.objects:
                TMP_COLL.objects.link(o)
                linked.append(o)
        invalidate_depsgraph()
        name = f"VH_{re.sub(r'[^A-Za-z0-9_]', '_', cls)}"
        ob = build_merged_object(name, items)
        for o in linked:
            TMP_COLL.objects.unlink(o)
        if ob is None:
            continue
        t = tris_of(ob.data)
        if t > OPT["veh_tris"]:
            # Source classes are 0.5-2.1 M triangles. The old 25 k budget (1-5 %) crumpled the body panels and their
            # interpolated normals mirrored the ground, so silver cars read black in both Lumen and the path tracer.
            mod = ob.modifiers.new("dec", "DECIMATE")
            mod.ratio = OPT["veh_tris"] / t
            mod.use_collapse_triangulate = True
            with bpy.context.temp_override(active_object=ob, object=ob, selected_editable_objects=[ob]):
                bpy.ops.object.modifier_apply(modifier=mod.name)
            smooth_with_creases(ob.data)
        paint_slots = [i for i, mt in enumerate(ob.data.materials) if mt and is_body_paint(mt.name)]
        veh_objs.append(ob)
        insts = []
        for e, hexcol in lst:
            tr = b2ue_transform(e.matrix_world)
            if hexcol:
                tr["color_srgb"] = [int(hexcol[i:i + 2], 16) / 255.0 for i in (0, 2, 4)]
            tr["name"] = e.name
            tr["hero_lot"] = zone_of(e) in HERO_ZONES
            insts.append(tr)
        mn, mx = union_bbox([ob])
        veh_manifest.append(dict(mesh=name, cls=cls, kind="vehicle", tris_source=t, tris=tris_of(ob.data),
                                 paint_material_slots=paint_slots,
                                 paint_material_names=[ob.data.materials[i].name for i in paint_slots],
                                 height_cm=round((mx.z - mn.z) * 100, 2), instances=insts))
    for tpl, lst in sorted(tpl_classes.items()):
        coll = lst[0].instance_collection
        base = Matrix.Translation(-coll.instance_offset)
        items = [(o, base @ o.matrix_world) for o in coll.all_objects if o.type in ("MESH", "CURVE", "FONT")]
        linked = []
        for o, _ in items:
            if o.name not in TMP_COLL.objects:
                TMP_COLL.objects.link(o)
                linked.append(o)
        invalidate_depsgraph()
        name = f"VT_{re.sub(r'[^A-Za-z0-9_]', '_', tpl)[:48]}"
        ob = build_merged_object(name, items)
        for o in linked:
            TMP_COLL.objects.unlink(o)
        if ob is None:
            continue
        veh_objs.append(ob)
        veh_manifest.append(dict(mesh=name, cls=tpl, kind="template", tris=tris_of(ob.data), paint_material_slots=[],
                                 instances=[dict(b2ue_transform(e.matrix_world), name=e.name) for e in lst]))
    export_glb(os.path.join(OUT, "Instances", "vehicles.glb"), veh_objs)
    free_objects(veh_objs)
    return layout_chunks, ism, veh_manifest


# ----------------------------------------------------------------------------------------------
# Grass tuft + lawns
# ----------------------------------------------------------------------------------------------
def export_grass_and_lawns(geo):
    import random
    rnd = random.Random(7931)
    bm = bmesh.new()
    uv = bm.loops.layers.uv.new("UVMap")
    # UV1.x = per-blade id: M_GrassTuft picks one of the source's four blade colours (Blade_Lush/Meadow/Olive/Straw3D)
    bid = bm.loops.layers.uv.new("BladeID")
    for b in range(24):
        ang = rnd.uniform(0, 2 * math.pi)
        r0 = math.sqrt(rnd.uniform(0.0, 1.0)) * 0.05
        base = Vector((math.cos(ang) * r0, math.sin(ang) * r0, 0))
        h = rnd.uniform(0.06, 0.15)
        blade_id = rnd.random()
        w = rnd.uniform(0.004, 0.007)
        lean_dir = Vector((math.cos(ang + rnd.uniform(-0.6, 0.6)), math.sin(ang + rnd.uniform(-0.6, 0.6)), 0))
        lean = rnd.uniform(0.15, 0.55)
        side = Vector((-lean_dir.y, lean_dir.x, 0))
        rows = []
        for s in range(4):
            t = s / 3.0
            p = base + lean_dir * (lean * h * t * t) + Vector((0, 0, h * t * (1 - 0.25 * lean * t)))
            ww = w * (1.0 - 0.85 * t)
            rows.append((bm.verts.new(p - side * ww), bm.verts.new(p + side * ww), t))
        for s in range(3):
            a0, a1, t0 = rows[s]
            b0, b1, t1 = rows[s + 1]
            f = bm.faces.new((a0, a1, b1, b0))
            for loop, (u, v) in zip(f.loops, ((0, t0), (1, t0), (1, t1), (0, t1))):
                loop[uv].uv = (u, v)
                loop[bid].uv = (blade_id, 0.0)
    me = bpy.data.meshes.new("SM_GrassTuft")
    bm.to_mesh(me)
    bm.free()
    mat = bpy.data.materials.new("Grass_Tuft")
    mat.use_nodes = True
    p = mat.node_tree.nodes.get("Principled BSDF")
    p.inputs["Base Color"].default_value = (0.12, 0.26, 0.05, 1)
    p.inputs["Roughness"].default_value = 0.6
    me.materials.append(mat)
    ob = bpy.data.objects.new("SM_GrassTuft", me)
    TMP_COLL.objects.link(ob)
    export_glb(os.path.join(OUT, "Instances", "grass_tuft.glb"), [ob])
    free_objects([ob])

    lawns = []
    for o in geo:
        if BLADES_RE.search(o.name):
            mn, mx = world_bbox(o)
            z = obj_zone(o)
            a, b = b2ue_pos(mn), b2ue_pos(mx)
            lawns.append(dict(name=o.name.replace("_Blades3D", ""), hero=z in HERO_ZONES,
                              source_blade_tris=sum(len(p.vertices) - 2 for p in o.data.polygons),
                              min_ue=[min(a[i], b[i]) for i in range(3)], max_ue=[max(a[i], b[i]) for i in range(3)]))
    # hero back-yard turf (no blade mesh in source) - include lawn surfaces of the hero lot as well
    for o in geo:
        if obj_zone(o) in HERO_ZONES and re.search(r"(Lawn|Turf)", o.name) and not BLADES_RE.search(o.name):
            mn, mx = world_bbox(o)
            if (mx.x - mn.x) * (mx.y - mn.y) < 2.0:
                continue
            a, b = b2ue_pos(mn), b2ue_pos(mx)
            nm = o.name
            if any(l["name"] == nm for l in lawns):
                continue
            lawns.append(dict(name=nm, hero=True, source_blade_tris=0,
                              min_ue=[min(a[i], b[i]) for i in range(3)], max_ue=[max(a[i], b[i]) for i in range(3)]))
    write_json("lawns_manifest.json", dict(note="3D grass blade meshes stripped; scatter SM_GrassTuft via HISM",
                                           stripped_blade_tris=sum(l["source_blade_tris"] for l in lawns),
                                           lawns=lawns))


# ----------------------------------------------------------------------------------------------
# Cameras, lighting, perches, easter eggs
# ----------------------------------------------------------------------------------------------
PERCHES = [
    # id, object regex, preferred cats, kind
    ("family_sectional", r"^Sofa_BenchSeat_Main$", ["cheezit"], "sofa"),
    ("family_chaise", r"^Sofa_BenchSeat_Chaise$", ["cheezit"], "sofa"),
    ("coffee_table", r"^Coffee_Large_Top$", ["oreo"], "table"),
    ("kitchen_counter", r"^Kit_RangeRun_CounterL$", ["oreo", "tokoyami"], "counter"),
    ("kitchen_peninsula", r"^Kit_Peninsula_Counter$", ["tokoyami", "oreo"], "counter"),
    ("sink_counter", r"^Kit_SinkCnt_(L|R)$", ["oreo"], "counter"),
    ("dining_table", r"^Dining_Table_Plank_", ["oreo"], "table"),
    ("family_window_stool", r"^WB\d+_Kitchen_stool$|^W[BFLR]\d+_Nook_stool$", ["cheezit"], "sill"),
    ("office_window_stool", r"^W[BFLR]\d+_Office_stool$", ["tokoyami"], "sill"),
    ("office_cat_condo", r"^Office_Cat_CondoT$", ["tokoyami"], "cattree"),
    ("family_cat_tree_top", r"^FamCat_TopPerch$", ["cheezit"], "cattree"),
    ("rattan_tower_top", r"^UnderStair_RattanCatTower_Cush_2$", ["oreo"], "cattree"),
    ("stair_mid_landing", r"^Stair_MidLanding_Deck$", ["oreo"], "stairs"),
    ("overlook_rail", r"^Rail_2F_LoftOverlook$", ["tokoyami"], "rail"),
    ("master_bed", r"^Master_Mattress$", ["cheezit"], "bed"),
    ("kid1_bed", r"^Kid1_Mattress$", ["tokoyami"], "bed"),
    ("kid1_headboard_ledge", r"^Kid1_HB_TopLedge$", ["tokoyami"], "ledge"),
    ("kid2_bed", r"^Kid2_Mattress$", ["cheezit"], "bed"),
    ("kid2_dresser", r"^Kid2_Dresser_TopSlab$", ["oreo"], "dresser"),
    ("bath1_vanity", r"^Bath1_Countertop$", ["tokoyami"], "vanity"),
    ("hallbath_vanity", r"^HallBath_Countertop$", ["oreo"], "vanity"),
    ("living_sofa", r"^LivSofa_Seat_", ["cheezit"], "sofa"),
    ("pergola_couch", r"^Patio_SofaW_(Seat|Cush)", ["cheezit"], "sofa"),
]


def export_meta(geo, vehicle_manifest, hero_layout, shell_bbox, nb_chunks, ism):
    # cameras
    cams = []
    for o in SCENE.objects:
        if o.type != "CAMERA":
            continue
        m = o.matrix_world
        fwd = (m.to_3x3() @ Vector((0, 0, -1))).normalized()
        up = (m.to_3x3() @ Vector((0, 1, 0))).normalized()
        cam = o.data
        sensor = cam.sensor_width
        hfov = 2 * math.degrees(math.atan(sensor / (2 * cam.lens)))
        cams.append(dict(name=o.name, pos_b=[round(x, 4) for x in m.translation], pos_ue=b2ue_pos(m.translation),
                         forward_ue=b2ue_dir(fwd), up_ue=b2ue_dir(up), lens_mm=cam.lens, sensor_mm=sensor,
                         hfov_deg=round(hfov, 3), ev_exposure=float(o.get("ev_exposure", 0.0)),
                         env_mode=str(o.get("env_mode", "")), aspect=[SCENE.render.resolution_x,
                                                                       SCENE.render.resolution_y]))
    cams.sort(key=lambda c: c["name"])
    write_json("cameras_manifest.json", dict(cameras=cams))

    # lighting
    sun = bpy.data.objects.get("Sun_SoCal_Daylight")
    ray_b = (sun.matrix_world.to_3x3() @ Vector((0, 0, -1))).normalized()
    world = SCENE.world
    sky = next((n for n in world.node_tree.nodes if n.bl_idname == "ShaderNodeTexSky"), None)
    bgs = [n for n in world.node_tree.nodes if n.bl_idname == "ShaderNodeBackground"]
    light = dict(
        sun=dict(name=sun.name, ray_dir_b=[round(x, 6) for x in ray_b], ray_dir_ue=b2ue_dir(ray_b),
                 strength_w_m2=sun.data.energy, color=list(sun.data.color)[:3],
                 angle_deg=round(math.degrees(sun.data.angle), 4),
                 elevation_deg=round(math.degrees(math.asin(-ray_b.z)), 3)),
        sky=dict(world=world.name, sky_type=sky.sky_type if sky else None,
                 lighting_background_strength=bgs[0].inputs[1].default_value if bgs else 1.0,
                 visible_background_strength=bgs[1].inputs[1].default_value if len(bgs) > 1 else 1.0),
        view=dict(view_transform=SCENE.view_settings.view_transform, look=SCENE.view_settings.look,
                  exposure=SCENE.view_settings.exposure),
        night_lights_disabled=[o.name for o in SCENE.objects if o.type == "LIGHT" and o.name.startswith("NightOpt")],
    )
    write_json("lighting_manifest.json", light)

    # perches
    perches = []
    for pid, rx, cats, kind in PERCHES:
        r = re.compile(rx)
        objs = [o for o in geo if r.search(o.name)]
        if not objs:
            log("  WARN perch not found:", pid)
            continue
        objs = objs[:1] if kind == "sill" else objs
        mn, mx = union_bbox(objs)
        top = Vector(((mn.x + mx.x) * 0.5, (mn.y + mx.y) * 0.5, mx.z))
        perches.append(dict(id=pid, kind=kind, cats=cats, top_ue=b2ue_pos(top),
                            extent_cm=[round((mx.x - mn.x) * 100, 1), round((mx.y - mn.y) * 100, 1)],
                            source=[o.name for o in objs][:6]))
    for v in vehicle_manifest:
        for inst in v["instances"]:
            if v["kind"] == "vehicle" and inst.get("hero_lot"):
                loc = inst["loc"]
                perches.append(dict(id="driveway_car_roof", kind="car", cats=["tokoyami", "oreo"],
                                    top_ue=[loc[0], loc[1], loc[2] + v["height_cm"]], extent_cm=[120, 120],
                                    source=[inst["name"]]))
    write_json("perches_manifest.json", dict(perches=perches))

    # easter eggs
    eggs_def = [
        ("studio_guitar", r"^(Gtr_Office_Acoustic_DL__|Office_.*(PreSonus|Studio|Interface|Monitor))", "Studio",
         "Dance_01_Bipedal_Groove"),
        ("family_tv", r"^Family_TV_65in$", "TV", "Dance_02_Catwalk_Shuffle"),
        ("retro_snes", r"^Family_L_SNES$", "TV", "Dance_02_Catwalk_Shuffle"),
        ("masterbath_speaker", r"^MasterBath_Speaker$", "Breakbeat", "Dance_03_Headspin_Breakdance"),
        ("jonah_ps5", r"^Kid1_PS5_", "Breakbeat", "Dance_03_Headspin_Breakdance"),
    ]
    eggs = []
    for eid, rx, groove, dance in eggs_def:
        r = re.compile(rx)
        objs = [o for o in geo if r.search(o.name)]
        if not objs:
            e = SCENE.objects.get("Gtr_Office_Acoustic_DL") if eid == "studio_guitar" else None
            if e is None:
                log("  WARN easter egg target not found:", eid)
                continue
            mn = e.matrix_world.translation - Vector((0.25, 0.25, 0.0))
            mx = e.matrix_world.translation + Vector((0.25, 0.25, 1.0))
        else:
            mn, mx = union_bbox(objs)
        a, b = b2ue_pos(mn), b2ue_pos(mx)
        eggs.append(dict(id=eid, groove=groove, dance=dance, min_ue=[min(a[i], b[i]) for i in range(3)],
                         max_ue=[max(a[i], b[i]) for i in range(3)]))
    dock = SCENE.objects.get("Living_Roborock_Dock")
    rob = None
    if dock:
        mn, mx = world_bbox(dock)
        rob = dict(dock_min_ue=b2ue_pos(mn), dock_max_ue=b2ue_pos(mx),
                   spawn_ue=b2ue_pos(Vector(((mn.x + mx.x) * 0.5, mn.y - 0.30, 0.10))))
    write_json("easter_eggs_manifest.json", dict(eggs=eggs, roborock=rob))

    write_json("world_layout.json", dict(
        units="UE cm", mapping="P_ue = (100*x_b, -100*y_b, 100*z_b)",
        hero_shell_bbox_ue=shell_bbox, hero_footprint_ue=dict(x=[0, 1220], y=[-1417, 0]),
        z_floor_1f=10, z_floor_2f=290, hero_static=hero_layout, neighborhood_chunks=nb_chunks,
        neighborhood_ism=ism, vehicles_and_templates=vehicle_manifest))


# ----------------------------------------------------------------------------------------------
# Sky bake + Cycles reference renders
# ----------------------------------------------------------------------------------------------
def bake_sky():
    src_world = SCENE.world
    res = []
    for variant, fac in (("environment_sky", 0.0), ("environment_sky_visible", 1.0)):
        w = src_world.copy()
        w.name = f"__bake_{variant}"
        nt = w.node_tree
        for l in list(nt.links):
            if l.from_node.bl_idname == "ShaderNodeLightPath":
                to = l.to_socket
                nt.links.remove(l)
                to.default_value = fac
        sc = bpy.data.scenes.new(f"__SKY_{variant}")
        sc.world = w
        sc.render.engine = "CYCLES"
        sc.cycles.samples = 16
        sc.cycles.use_denoising = False
        sc.render.resolution_x = 4096
        sc.render.resolution_y = 2048
        sc.render.resolution_percentage = 100
        sc.view_settings.view_transform = "Standard"
        sc.view_settings.look = "None"
        sc.view_settings.exposure = 0.0
        sc.render.film_transparent = False
        cam_data = bpy.data.cameras.new("__skycam")
        cam_data.type = "PANO"
        try:
            cam_data.panorama_type = "EQUIRECTANGULAR"
        except AttributeError:
            cam_data.cycles.panorama_type = "EQUIRECTANGULAR"
        cam = bpy.data.objects.new("__skycam", cam_data)
        sc.collection.objects.link(cam)
        # look along +X (Blender), Z up: equirect centre = +X
        cam.rotation_euler = (math.radians(90), 0, math.radians(-90))
        sc.camera = cam
        sc.render.image_settings.file_format = "OPEN_EXR"
        sc.render.image_settings.color_depth = "32"
        sc.render.image_settings.exr_codec = "ZIP"
        path = os.path.join(OUT, "Sky", variant + ".exr")
        sc.render.filepath = path
        bpy.ops.render.render(write_still=True, scene=sc.name)
        img = bpy.data.images.load(path)
        # brightest pixel (sun-side) for orientation calibration (also forces the pixel load)
        import array
        px = array.array("f", [0.0]) * (img.size[0] * img.size[1] * 4)
        img.pixels.foreach_get(px)
        # Radiance HDR copy for UE TextureCube import
        hdr = bpy.data.images.new(f"__{variant}_hdr", img.size[0], img.size[1], alpha=False, float_buffer=True)
        hdr.pixels.foreach_set(px)
        hdr.filepath_raw = os.path.join(OUT, "Sky", variant + ".hdr")
        hdr.file_format = "HDR"
        hdr.save()
        best, bi = -1.0, 0
        W, H = img.size
        for y in range(0, H // 2, 4):
            row = y * W * 4
            for x in range(0, W, 4):
                i = row + x * 4
                lum = px[i] * 0.2126 + px[i + 1] * 0.7152 + px[i + 2] * 0.0722
                if lum > best:
                    best, bi = lum, (x, y)
        res.append(dict(variant=variant, exr=f"Sky/{variant}.exr", hdr=f"Sky/{variant}.hdr", width=W, height=H,
                        brightest_px=list(bi), brightest_uv=[bi[0] / W, 1.0 - bi[1] / H], brightest_lum=best,
                        camera="equirect centre column = Blender +X, image top = +Z"))
        log("  sky", variant, "brightest", bi, best)
    write_json("sky_manifest.json", dict(maps=res, lighting_scale_note="radiance in Blender W/m^2/sr units; "
                                                                        "sun strength is in W/m^2"))


# ----------------------------------------------------------------------------------------------
# Main
# ----------------------------------------------------------------------------------------------
def main():
    log("source:", SRC_BLEND, "steps:", sorted(OPT["steps"]))
    if "refs" in OPT["steps"]:
        log("the 'refs' step moved to tools/graphics_audit/render_cycles_reference.py (graphics audit)")
        if OPT["steps"] == {"refs"}:
            return
    if "lightpath" in OPT["steps"]:
        # light-path transparency of every material (read-only scan; merged into _translucent_materials.json)
        lp = {m.name: r for m in bpy.data.materials for r in [light_path_transparency(m)] if r}
        mp = os.path.join(OUT, "Manifests", "_translucent_materials.json")
        man = json.load(open(mp, encoding="utf-8")) if os.path.exists(mp) else {}
        man["light_path_transparent"] = dict(sorted(lp.items()))
        with open(mp, "w", encoding="utf-8") as f:
            json.dump(man, f, indent=1)
        log("lightpath: %d materials with Light Path transparency:" % len(lp), json.dumps(lp))
        if OPT["steps"] == {"lightpath"}:
            return
    if "matfix" in OPT["steps"]:
        # patch already-exported GLBs in place (export_glb applies the same fix to fresh exports)
        for root, _dirs, files in os.walk(OUT):
            for fn in files:
                if fn.lower().endswith(".glb"):
                    fix_glb_materials(os.path.join(root, fn))
        log("matfix:", json.dumps(dict(MATFIX_STATS)))
    if "sky" in OPT["steps"]:
        bake_sky()
        # the game tonemapper is this scene's own view transform (AgX + look), baked to a LUT
        sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "graphics_audit"))
        import view_lut
        path, meta = view_lut.bake(SCENE, os.path.join(OUT, "ViewTransform"))
        log("  view transform LUT:", meta["view_transform"], "/", meta["look"], "->", os.path.relpath(path, OUT))
    need_geo = OPT["steps"] & {"hero", "doors", "props", "instances", "lawns", "meta"}
    if not need_geo:
        return
    geo, veh, tpl = all_scene_geometry()
    invalidate_depsgraph()
    log(f"geometry objects: {len(geo)}  vehicle instances: {len(veh)}  template instances: {len(tpl)}")
    excluded = set()
    excluded |= export_doors(geo)
    excluded |= export_props(geo, excluded) if OPT["steps"] & {"props", "hero"} else set()
    hero_layout, shell_bbox = ([], None)
    if "hero" in OPT["steps"]:
        hero_layout, shell_bbox = export_hero(geo, excluded)
        with open(os.path.join(OUT, "Manifests", "_hero_layout.json"), "w") as f:
            json.dump(dict(hero_static=hero_layout, shell_bbox=shell_bbox), f)
    else:
        p = os.path.join(OUT, "Manifests", "_hero_layout.json")
        if os.path.exists(p):
            d = json.load(open(p))
            hero_layout, shell_bbox = d["hero_static"], d["shell_bbox"]
    nb_chunks, ism, vehm = [], [], []
    if "instances" in OPT["steps"]:
        nb_chunks, ism, vehm = export_instances(geo, veh, tpl)
        with open(os.path.join(OUT, "Manifests", "_instances.json"), "w") as f:
            json.dump(dict(nb_chunks=nb_chunks, ism=ism, veh=vehm), f)
    else:
        p = os.path.join(OUT, "Manifests", "_instances.json")
        if os.path.exists(p):
            d = json.load(open(p))
            nb_chunks, ism, vehm = d["nb_chunks"], d["ism"], d["veh"]
    if "lawns" in OPT["steps"]:
        export_grass_and_lawns(geo)
    if "meta" in OPT["steps"]:
        export_meta(geo, vehm, hero_layout, shell_bbox, nb_chunks, ism)
    log("uv-bake stats:", json.dumps(dict(sorted(UV_STATS.items()))))
    with open(os.path.join(OUT, "Manifests", "_uv_bake.json"), "w") as f:
        json.dump(dict(stats=UV_STATS, materials={k: (None if v is None else dict(src=v["src"], projection=v["projection"],
                       maps=[[list(map(list, A)), list(b), nz] for A, b, nz in v["maps"]]))
                       for k, v in sorted(UV_SPECS.items())}), f, indent=1)
    log("chain bakes: %d (Cycles texture-space bakes in %s)" % (len(BAKED_CHAINS), os.path.join(OUT, "Baked")))
    log("nested shader mixes reduced to a Principled BSDF: %d" % len(NESTED_MIX), json.dumps(sorted(NESTED_MIX)))
    log("extra material outputs removed: %d" % len(PRUNED_OUTPUTS), json.dumps(sorted(PRUNED_OUTPUTS)))
    with open(os.path.join(OUT, "Manifests", "_baked_chains.json"), "w") as f:
        json.dump(dict(sorted(BAKED_CHAINS.items())), f, indent=1)
    log("glb material fixes:", json.dumps(dict(MATFIX_STATS)))
    if TRANSLUCENT or BASE_TINT or ALPHA_FIX or SHEEN:
        # merged with the previous file so a partial --steps run keeps the other assets' entries
        mp = os.path.join(OUT, "Manifests", "_translucent_materials.json")
        old = {}
        if os.path.exists(mp):
            with open(mp, "r", encoding="utf-8") as f:
                old = json.load(f)
        merged = {}
        for key, cur in (("translucent", TRANSLUCENT), ("base_tint", BASE_TINT), ("alpha_fix", ALPHA_FIX), ("sheen", SHEEN)):
            d = dict(old.get(key, {}))
            d.update(cur)
            merged[key] = dict(sorted(d.items()))
        merged["opaque"] = sorted((set(old.get("opaque", [])) - set(TRANSLUCENT)) | OPAQUE)
        if "light_path_transparent" in old:
            merged["light_path_transparent"] = old["light_path_transparent"]
        with open(mp, "w", encoding="utf-8") as f:
            json.dump(merged, f, indent=1)
    log("done. source blend untouched:", SRC_BLEND)


main()
