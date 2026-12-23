"""
Cat Simulator - the game's reading of a Blender material description (Manifests/_materials.json).

Pure Python (no bpy, no unreal): the exporter uses it to split meshes into opaque / translucent parts exactly the
way the world builder will render them, the world builder turns each spec into a material instance, and the
parity tools compare specs offline. Every decision comes from the shading data the exporter read from the node
tree - which lobes the camera ray sees, their weights and masks, the Principled inputs, the volume, and what
shadow / bounce rays see (Cycles Light Path). Names are only used where the data cannot decide (physics surface
ties), and those cases are reported.
"""

LUM = (0.2126, 0.7152, 0.0722)
CH_MASK = {"R": (1, 0, 0, 0), "G": (0, 1, 0, 0), "B": (0, 0, 1, 0), "A": (0, 0, 0, 1),
           "RGB": (0.2126, 0.7152, 0.0722, 0)}  # RGB: Blender's colour-to-float (luminance)
PHYS = ["WoodLVP", "Tile", "Quartz", "RugPlush", "LawnGrass", "Concrete", "Fabric", "Metal"]
PHYS_KEYWORDS = [  # tie-break only (see physics_surface)
    ("LawnGrass", ("grass", "lawn", "turf")),
    ("RugPlush", ("rug", "carpet", "mat_bath", "doormat")),
    ("Quartz", ("quartz", "countertop", "counter", "marble", "granite")),
    ("Tile", ("tile", "ceramic", "porcelain", "grout", "shower_floor")),
    ("WoodLVP", ("floor", "lvp", "wood", "oak", "walnut", "plank", "stair", "tread", "deck")),
    ("Fabric", ("fabric", "linen", "cushion", "sofa", "sectional", "duvet", "pillow", "blanket", "bed", "uphol", "velvet", "couch")),
    ("Metal", ("metal", "steel", "alum", "chrome", "iron", "brass", "nickel", "car", "paint")),
    ("Concrete", ("concrete", "stucco", "driveway", "paver", "asphalt", "road", "sidewalk", "coping", "plaster", "stone", "brick")),
]
TRANSMISSIVE = 0.3   # Principled Transmission Weight from which a surface is glass
FROSTED_ROUGH = 0.25  # transmission roughness from which glass scatters (frosted)
SOFT_BLEND = 0.15    # coverage textures with more partial texels than this blend; fewer are alpha-tested


def const(b, default, textures):
    """Constant of a binding (value, estimate or texture mean); colours as [r, g, b, a], scalars as float."""
    if not isinstance(b, dict):
        return default
    if "tex" in b:
        t = textures.get(b["tex"]) or {}
        m = t.get("mean") or [0.5, 0.5, 0.5]
        if isinstance(default, list):
            return list(m[:3]) + [1.0]
        if b["ch"] == "A":
            return 1.0
        if b["ch"] in ("R", "G", "B"):
            return m["RGB".index(b["ch"])]
        return sum(m[i] * LUM[i] for i in range(3))
    v = b.get("v")
    if v is None:
        return default
    if isinstance(default, list):
        return (list(v) + [1.0] * 4)[:4] if isinstance(v, list) else [float(v)] * 3 + [1.0]
    return float(sum(v[i] * LUM[i] for i in range(3))) if isinstance(v, list) else float(v)


def soft_fraction(b, textures):
    """Fraction of a coverage texture's texels strictly between 0 and 1 (exporter stats). Unknown = cut-out."""
    t = textures.get(b["tex"], {})
    soft = t.get("soft") or {}
    if b["ch"] in soft:
        return soft[b["ch"]]
    if len(b["ch"]) > 1 and all(c in soft for c in "RGB"):
        return max(soft[c] for c in "RGB")
    if b["ch"] == "A" and "alpha_soft" in t:
        return t["alpha_soft"]
    return 0.0


def bindings(desc):
    """Every texture binding of a description (leaf inputs, mask chains, normal maps)."""
    out = []

    def walk(x):
        if isinstance(x, dict):
            if "tex" in x:
                out.append(x)
            for v in x.values():
                walk(v)
        elif isinstance(x, list):
            for v in x:
                walk(v)
    walk(desc.get("leaves"))
    walk(desc.get("rays"))
    return out


def analyse(desc, textures):
    """The shading model of a Blender material as the camera (and shadow / bounce) rays see it."""
    leaves = desc.get("leaves") or []
    rays = desc.get("rays") or {}
    a = dict(principled=None, p_weight=0.0, translucent=None, t_weight=0.0, transparent=0.0, mask=None, glossy=[],
             glass=None, emission=[], diffuse=None, sss=None, notes=[], rim=set())
    for i, w, mk in rays.get("camera", []):
        leaf = leaves[i]
        t = leaf["type"]
        tex_masks = [m for m in mk if "tex" in m]
        if t == "BsdfTransparent":
            if tex_masks:
                # the visible part is the complement of the Transparent side of the mix
                a["mask"] = dict(tex_masks[-1], invert=not tex_masks[-1].get("invert", False))
            else:
                a["transparent"] += w
        elif t == "BsdfPrincipled":
            if a["principled"] is None or w > a["p_weight"]:
                if a["principled"] is not None:
                    a["notes"].append("several Principled lobes: the heaviest is used")
                a["principled"], a["p_weight"] = leaf["inputs"], w
        elif t == "BsdfTranslucent":
            a["translucent"] = leaf["inputs"]
            a["t_weight"] += w
        elif t in ("BsdfAnisotropic", "BsdfGlossy"):
            if any(m.get("side") == 2 and m.get("approx", "").startswith(("Fresnel", "LayerWeight")) for m in mk):
                a["rim"].add(len(a["glossy"]))  # weighted by a Fresnel / Layer Weight factor: a clear coat's reflection
            a["glossy"].append((leaf["inputs"], w, bool(mk)))
        elif t in ("BsdfGlass", "BsdfRefraction"):
            a["glass"] = leaf["inputs"]
        elif t == "Emission":
            a["emission"].append((leaf["inputs"], w))
        elif t == "BsdfDiffuse":
            a["diffuse"] = leaf["inputs"]
        elif t == "SubsurfaceScattering":
            a["sss"] = leaf["inputs"]
        else:
            a["notes"].append("lobe %s not reproduced" % t)
    # what shadow and diffuse-bounce rays see (Cycles Light Path): a plain Transparent BSDF = pass-through
    for r in ("shadow", "diffuse"):
        lobes = rays.get(r)
        if lobes is None:
            continue
        tr = [(leaves[i], w) for i, w, mk in lobes if leaves[i]["type"] == "BsdfTransparent" and not mk]
        if tr and sum(w for _l, w in tr) > 0.5:
            c = const(tr[0][0]["inputs"].get("Color"), [1.0, 1.0, 1.0, 1.0], textures)
            a["lp_" + r] = [max(0.0, min(1.0, x)) for x in c[:3]]
    vol = [leaves[i] for i, w, mk in desc.get("volume", [])]
    a["volume"] = next((v["inputs"] for v in vol if v["type"] in ("VolumeAbsorption", "PrincipledVolume")), None)
    p = a["principled"] or {}
    a["transmission"] = 1.0 if a["glass"] is not None else const(p.get("Transmission Weight"), 0.0, textures)
    a["roughness"] = const((a["glass"] or p).get("Roughness"), 0.5, textures)
    a["sheen"] = const(p.get("Sheen Weight"), 0.0, textures)
    a["coat"] = const(p.get("Coat Weight"), 0.0, textures)
    a["metallic"] = const(p.get("Metallic"), 0.0, textures)
    a["alpha"] = p.get("Alpha")
    return a


def specular(p, textures):
    """UE Specular (F0 / 0.08) from the Principled IOR and Specular IOR Level (F0 = ((n-1)/(n+1))^2 * 2 * level)."""
    ior = const(p.get("IOR"), 1.5, textures)
    lvl = const(p.get("Specular IOR Level"), 0.5, textures)
    f0 = ((ior - 1.0) / (ior + 1.0)) ** 2 * 2.0 * lvl
    return max(0.0, min(1.0, f0 / 0.08))


class Spec:
    """Parameters of one material instance: master key, scalar / vector / texture / switch parameters, instance
    overrides (blend, two-sided, shading model) and the extras the world builder applies (PT twin, no shadow)."""

    def __init__(self, master):
        self.master = master
        self.scalar, self.vector, self.texture, self.switch = {}, {}, {}, {}
        self.overrides = None
        self.twin = None
        self.no_shadow = False
        self.two_sided = True
        self.notes = []
        self.phys = None
        self.phys_info = None
        self.translucent = False  # "imported" only: the exporter's opaque / translucent split of the kept material

    def tex(self, param, b, role):
        self.texture[param] = dict(tid=b["tex"], role=role, extension=b.get("extension"), interpolation=b.get("interpolation"))

    def as_dict(self):
        return dict(master=self.master, scalar=self.scalar, vector=self.vector, texture=self.texture,
                    switch=self.switch, overrides=self.overrides, twin=self.twin, no_shadow=self.no_shadow,
                    notes=self.notes, phys=self.phys, ue_translucent=self.ue_translucent())

    def ue_translucent(self):
        """True when UE renders the surface with a translucent blend mode (the exporter splits those faces off:
        Lumen treats a mesh with any opaque section as opaque, see export_to_unreal.ue_translucent)."""
        if self.master == "imported":
            return self.translucent  # what the glTF reading it keeps was split as
        if self.master in ("glass", "frosted", "frosted_diffusing"):
            return True
        return bool(self.overrides and self.overrides["blend"] == "TRANSLUCENT")


def _scalar(s, prefix, b, default, textures, scale=1.0, invert=False):
    """Factor x (Offset + dot(Tex, Mask)) inputs of the Principled master."""
    if isinstance(b, dict) and "tex" in b:
        k = CH_MASK.get(b["ch"], CH_MASK["RGB"])
        s.tex(prefix + "Tex", b, "data")
        s.vector[prefix + "Mask"] = [-x if invert else x for x in k]
        s.scalar[prefix + "Offset"] = 1.0 if invert else 0.0
        s.scalar[prefix] = scale
        return
    v = const(b, default, textures)
    s.scalar[prefix] = scale * ((1.0 - v) if invert else v)


def _color(s, tex_param, tint_param, b, default, textures, scale=1.0):
    if isinstance(b, dict) and "tex" in b:
        s.tex(tex_param, b, "color")
        s.vector[tint_param] = [scale, scale, scale, 1.0]
        return
    c = const(b, default, textures)
    s.vector[tint_param] = [c[0] * scale, c[1] * scale, c[2] * scale, 1.0]


def _normal(s, b, textures):
    """Tangent-space Normal Map -> NormalTex / NormalScale; Bump and other normal sources are not representable."""
    if not isinstance(b, dict):
        return
    nm = b.get("normal_map")
    if nm is not None:
        c = nm.get("color") or {}
        if nm.get("space") != "TANGENT":
            s.notes.append("normal map space %s" % nm.get("space"))
        if "tex" in c:
            s.tex("NormalTex", c, "normal")
            s.scalar["NormalScale"] = float(const(nm.get("strength"), 1.0, textures))
            return
        s.notes.append("normal map without image")
    elif "bump" in b:
        s.notes.append("bump (%s) not reproduced" % ("textured" if "tex" in (b["bump"].get("height") or {}) else "procedural"))


def _textured_inputs(s, p, textures):
    """Base colour / normal / roughness / specular of the textured masters (TexturedInputs in the editor library)."""
    _color(s, "BaseColorTex", "BaseColorTint", p.get("Base Color"), [0.8, 0.8, 0.8, 1.0], textures)
    _normal(s, p.get("Normal"), textures)
    rb = p.get("Roughness")
    if isinstance(rb, dict) and "tex" in rb:
        s.tex("RoughnessTex", rb, "data")
        s.vector["RoughnessMask"] = list(CH_MASK.get(rb["ch"], CH_MASK["RGB"]))
        s.switch["UseRoughnessTex"] = True
        s.scalar["Roughness"] = 1.0
    else:
        s.scalar["Roughness"] = const(rb, 0.5, textures)
    s.scalar["Specular"] = specular(p, textures)  # Blender's F0 from IOR x level (the earlier builds: glTF factor only)


# Glass calibration. The glass masters were tuned against the Cycles references with these instances; the values
# are kept as calibrations selected by the material data (base colour luminance / saturation, roughness, alpha):
GLASS_DARK = dict(TransmittanceColor=[0.45, 0.47, 0.48, 1.0], Opacity=0.12)     # dark tint (base luminance < 0.05)
GLASS_VEHICLE = dict(TransmittanceColor=[0.32, 0.35, 0.36, 1.0], Opacity=0.18)  # vehicle glass without a base tint
DARK_LUM = 0.05
TINTED = 0.15  # max - min of the base colour from which glass transmits its own colour


def _alpha_pane(a, textures):
    """Constant Principled Alpha < 1 without transmission, masks or a texture: a thin see-through pane."""
    al = a["alpha"]
    return (a["principled"] is not None and a["mask"] is None and isinstance(al, dict) and "tex" not in al
            and const(al, 1.0, textures) < 0.999 and a["translucent"] is None)


def _glossy_pane(a):
    """Transparent BSDF mixed with glossy lobes only (no diffuse base): clear glass built from BSDF nodes."""
    return a["transparent"] > 0.01 and a["glossy"] and a["principled"] is None and a["diffuse"] is None and a["sss"] is None


def _glass_spec(a, textures, vehicle):
    p = a["principled"] or {}
    g = a["glass"] or p
    if a["transmission"] >= TRANSMISSIVE:
        bb = g.get("Color" if a["glass"] else "Base Color")
        base = const(bb, [1.0, 1.0, 1.0, 1.0], textures)
        rough = a["roughness"]
        if vehicle and (a["glass"] is not None or (isinstance(bb, dict) and "(in group)" in bb.get("approx", ""))):
            # vehicle glass whose tint is no plain Principled colour (a Glass BSDF, or estimated inside a node group):
            # the vehicle calibration, as the glass was tuned
            base = None
    elif _glossy_pane(a):
        base, rough = None, 0.0
    else:  # alpha pane: frosted when mostly covered or rough, else a dark tinted pane
        al = const(a["alpha"], 1.0, textures)
        base, rough = None, (1.0 if al < 0.6 else a["roughness"])
    frosted = rough >= FROSTED_ROUGH
    diffusing = a["translucent"] is not None and a["t_weight"] > 0.05
    # rough transmission + a Translucent lobe: a diffusing pane that Cycles lights from outside (DaylightGlow)
    s = Spec("frosted_diffusing" if frosted and diffusing else ("frosted" if frosted else "glass"))
    if base is not None:
        lum = sum(base[i] * LUM[i] for i in range(3))
        tinted = max(base[:3]) - min(base[:3]) > TINTED and lum >= DARK_LUM
        if not frosted and lum < DARK_LUM:
            s.vector.update(TransmittanceColor=GLASS_DARK["TransmittanceColor"])
            s.scalar["Opacity"] = GLASS_DARK["Opacity"]
        elif vehicle and not frosted:
            s.vector["TransmittanceColor"] = [max(0.02, min(1.0, x)) for x in base[:3]] + [1.0]
        elif tinted:
            s.vector["TransmittanceColor"] = base[:3] + [1.0]
        # else: the master's clear-glass calibration (TransmittanceColor 0.95, Roughness 0.02 / frosted 0.38)
    elif vehicle and (_glossy_pane(a) or a["transmission"] >= TRANSMISSIVE):
        s.vector.update(TransmittanceColor=GLASS_VEHICLE["TransmittanceColor"])
        s.scalar["Opacity"] = GLASS_VEHICLE["Opacity"]
    elif not frosted:
        s.vector.update(TransmittanceColor=GLASS_DARK["TransmittanceColor"])
        s.scalar["Opacity"] = GLASS_DARK["Opacity"]
    s.scalar["LightPathShadowTransparent"] = 1.0 if "lp_shadow" in a else 0.0
    s.scalar["LightPathDiffuseTransparent"] = 1.0 if "lp_diffuse" in a else 0.0
    lpc = a.get("lp_shadow") or a.get("lp_diffuse")
    if lpc:
        s.vector["LightPathTransparentColor"] = lpc[:3] + [1.0]
    if s.master == "frosted_diffusing":
        s.twin = dict()  # path-tracer twin: the FrostedPanePT master's calibration (derived from this material's lobes)
    return s


def _game_principled(s, g, desc, textures, emission_scale):
    """Principled master from the exporter's game view (one Principled BSDF + its alpha decision)."""
    p = dict(g["principled"])
    bc = p.get("Base Color")
    if isinstance(bc, dict) and "straight" in bc:
        # Cycles shows the straight colour under a cut-out mask; the premultiplied image (RGB x mask) the exporter
        # also writes is the glTF exporter's packing, which darkens the mask edges and the distant mips
        st = bc["straight"]
        p["Base Color"] = st if isinstance(st, dict) else dict({k: v for k, v in bc.items() if k != "straight"}, tex=st)
    al = p.get("Alpha")
    if isinstance(al, dict) and "cycles" in al:
        # the glTF reading took the image under a Math / Invert chain; Cycles' evaluated mask is the Blender look
        p["Alpha"] = al["cycles"]
    _color(s, "BaseColorTex", "BaseColorTint", p.get("Base Color"), [0.8, 0.8, 0.8, 1.0], textures)
    if g.get("base_tint") and "BaseColorTex" in s.texture:
        s.vector["BaseColorTint"] = list(g["base_tint"][:3]) + [1.0]  # the baked-away chain's average tint
    _scalar(s, "Metallic", p.get("Metallic"), 0.0, textures)
    _scalar(s, "Roughness", p.get("Roughness"), 0.5, textures)
    lvl = p.get("Specular IOR Level")
    if isinstance(lvl, dict) and "tex" in lvl:
        # a textured level: SpecularTex x F0(IOR) x 2 / 0.08 per pixel (glTF had dropped the map)
        ior = const(p.get("IOR"), 1.5, textures)
        _scalar(s, "Specular", lvl, 0.5, textures, scale=((ior - 1.0) / (ior + 1.0)) ** 2 * 2.0 / 0.08)
    else:
        s.scalar["Specular"] = specular(p, textures)  # Blender's F0 (the earlier builds: the glTF specular mapping)
    _normal(s, p.get("Normal"), textures)
    shading = "DEFAULT_LIT"
    coat = const(p.get("Coat Weight"), 0.0, textures)
    if coat > 0.0:
        shading = "CLEAR_COAT"
        s.scalar["ClearCoat"] = coat
        s.scalar["ClearCoatRoughness"] = const(p.get("Coat Roughness"), 0.03, textures)
    em_s = const(p.get("Emission Strength"), 0.0, textures)
    if em_s > 0.0:
        _color(s, "EmissionTex", "EmissionColor", p.get("Emission Color"), [1.0, 1.0, 1.0, 1.0], textures, em_s * emission_scale)
    else:
        # Emission shaders in the tree as Cycles evaluates them (the normaliser kept a linked Strength's unset socket
        # value, 0): the heaviest Emission lobe, at its camera-ray weight
        em = max(analyse(desc, textures)["emission"], key=lambda e: e[1], default=None)
        if em is not None and const(em[0].get("Strength"), 0.0, textures) * em[1] > 0.0:
            _color(s, "EmissionTex", "EmissionColor", em[0].get("Color"), [1.0, 1.0, 1.0, 1.0], textures,
                   const(em[0].get("Strength"), 0.0, textures) * em[1] * emission_scale)
    al = p.get("Alpha")
    fix = g.get("alpha_fix")
    blend = "OPAQUE"
    if isinstance(al, dict) and "tex" in al and fix != "OPAQUE":
        _scalar(s, "Opacity", al, 1.0, textures)
        blend = "MASKED" if fix == "MASK" else "TRANSLUCENT"
    elif isinstance(al, dict) and "tex" not in al and fix != "OPAQUE" and const(al, 1.0, textures) < 0.999:
        # (a linked Alpha that evaluates to 1 is opaque, as in Cycles - glTF made it BLEND, e.g. the pickup's
        # "smooth black palstic": Invert(black) = 1)
        s.scalar["Opacity"] = const(al, 1.0, textures)
        blend = "TRANSLUCENT"
    else:
        s.scalar["Opacity"] = 1.0
    s.overrides = dict(blend=blend, two_sided=not desc.get("backface_culling", False), shading=shading, clip=0.5)


def material_spec(name, desc, textures, emission_scale, vehicle=False):
    """Spec for one Blender material. emission_scale: Blender radiance -> UE luminance (SUN_LUX / sun strength).
    vehicle: the material is on a vehicle mesh (glass there uses the vehicle calibration).

    master "imported" = keep the material imported with the mesh (glTF -> Interchange), only for a surface whose
    camera rays reach no shading lobe the model reads (see the HYBRID note)."""
    s = _material_spec(name, desc, textures, emission_scale, vehicle)
    a = analyse(desc, textures)
    if s.master in ("principled", "fabric") and not any((a["principled"], a["diffuse"], a["sss"], a["glossy"], a["glass"],
                                                         a["emission"], a["translucent"])):
        s = _imported(s, "HYBRID no shading lobe the model reads: the glTF exporter's reading is kept "
                         "(Blender-release dependent)")
    return s


def _lobes_beyond_principled(a):
    """Lobes a single Principled BSDF drops (the exporter's game view keeps the first Principled of a nested mix):
    Translucent leaves, glossy layers, Emission shaders, Diffuse / Subsurface lobes."""
    return bool((a["translucent"] is not None and a["t_weight"] > 0.05) or a["glossy"] or a["emission"]
                or a["diffuse"] is not None or a["sss"] is not None)


def _imported(s, note, translucent=None):
    """Keep the imported material. translucent: how the exporter splits its faces (default: as the reading it
    replaces, which is how the glTF of the earlier builds was split)."""
    t = Spec("imported")
    t.translucent = s.ue_translucent() if translucent is None else translucent
    t.notes = s.notes + [note]
    t.phys, t.phys_info, t.two_sided = s.phys, s.phys_info, s.two_sided
    return t


def _material_spec(name, desc, textures, emission_scale, vehicle=False):
    a = analyse(desc, textures)
    p = a["principled"] or {}
    gp = (desc.get("game") or {}).get("principled")  # the exporter's single-Principled view (shading inputs)
    two_sided = not desc.get("backface_culling", False)
    vol = a["volume"]
    if a["transmission"] >= TRANSMISSIVE and vol is not None:
        # a transmissive surface around an absorbing medium: water (SingleLayerWater, coefficients per cm)
        s = Spec("water")
        c = const(vol.get("Color"), [1.0, 1.0, 1.0, 1.0], textures)
        dens = const(vol.get("Density"), 1.0, textures)
        s.vector["Absorption"] = [(1.0 - x) * dens / 100.0 for x in c[:3]] + [0.0]
        # surface roughness: the master's calibrated 0.03 (with its ripple normal) - Blender's flat-water value is
        # not used, the look was tuned on the master
        s.notes.append("surface normal: the master's ripple (Blender: %s)" % ("bump" if "bump" in (p.get("Normal") or {}) else "flat"))
        s.no_shadow = "lp_shadow" in a
    elif a["transmission"] >= TRANSMISSIVE or _alpha_pane(a, textures) or _glossy_pane(a):
        s = _glass_spec(a, textures, vehicle)
    elif a["translucent"] is not None and a["t_weight"] > 0.05 and ("lp_shadow" in a or "lp_diffuse" in a):
        # Principled + Translucent sheet whose shadow / bounce rays pass a Transparent BSDF (Cycles Light Path)
        s = Spec("translucent_sheet")
        _textured_inputs(s, gp or p, textures)
        s.scalar["TranslucentWeight"] = a["t_weight"] / max(1e-6, a["t_weight"] + a["p_weight"])
        lpc = a.get("lp_shadow") or a.get("lp_diffuse")
        s.scalar["LightPathTransparent"] = sum(lpc) / 3.0
    elif a["sheen"] > 0.02 and a["mask"] is None and a["transparent"] < 0.01 and \
            not (isinstance(a["alpha"], dict) and ("tex" in a["alpha"] or const(a["alpha"], 1.0, textures) < 0.999)):
        s = Spec("fabric")
        _textured_inputs(s, gp or p, textures)
        r = max(0.1, min(1.0, const(p.get("Sheen Roughness"), 0.5, textures)))
        st = const(p.get("Sheen Tint"), [1.0, 1.0, 1.0, 1.0], textures)
        s.scalar["SheenWeight"] = a["sheen"]
        s.vector["SheenColor"] = st[:3] + [1.0]
        # Cycles sheen profile fitted to the furnace test (roughness 0.5: K 0.69, P 2.16; 0.3: K 0.73, P 5.06)
        s.scalar["SheenK"] = max(0.3, min(1.0, 0.69 + (0.5 - r) * 0.2))
        s.scalar["SheenP"] = max(1.2, min(8.0, 2.16 + (0.5 - r) * 14.5))
    elif (desc.get("game") or {}).get("principled") is not None and not _lobes_beyond_principled(a):
        s = Spec("principled")
        _game_principled(s, desc["game"], desc, textures, emission_scale)
        two_sided = s.overrides["two_sided"]
    else:
        s = Spec("principled")
        base_gl = [g for j, g in enumerate(a["glossy"]) if j not in a["rim"]]
        coat_gl = [g for j, g in enumerate(a["glossy"]) if j in a["rim"]]
        src = p or a["diffuse"] or a["sss"] or (base_gl or a["glossy"] or [(None,)])[0][0] or {}
        base_b = src.get("Base Color") if p else src.get("Color")
        vis = a["p_weight"] if p else 1.0
        _color(s, "BaseColorTex", "BaseColorTint", base_b, [0.8, 0.8, 0.8, 1.0], textures,
               vis / max(1e-6, vis + a["t_weight"]) if a["translucent"] is not None else 1.0)
        if p:
            _scalar(s, "Metallic", p.get("Metallic"), 0.0, textures)
            _scalar(s, "Roughness", p.get("Roughness"), 0.5, textures)
            s.scalar["Specular"] = specular(p, textures)
            _normal(s, p.get("Normal"), textures)
        else:
            glossy_only = not a["diffuse"] and not a["sss"] and a["glossy"]
            s.scalar["Metallic"] = 1.0 if glossy_only and base_gl else 0.0
            _scalar(s, "Roughness", src.get("Roughness"), 0.5, textures)
            s.scalar["Specular"] = 0.5 if glossy_only or a["glossy"] else 0.0
            _normal(s, src.get("Normal"), textures)
            if glossy_only and not base_gl:
                # only a Fresnel-weighted reflection over an empty side: a black dielectric (its specular is the Fresnel)
                s.vector["BaseColorTint"] = [0.0, 0.0, 0.0, 1.0]
                s.texture.pop("BaseColorTex", None)
            if a["sss"] or a["diffuse"]:
                s.notes.append("diffuse / subsurface lobes as a Principled base")
        if not src:
            # no reflecting lobe at all (an Emission shader alone, lit or switched off): black, as Cycles shows it
            s.vector["BaseColorTint"] = [0.0, 0.0, 0.0, 1.0]
            s.texture.pop("BaseColorTex", None)
            s.scalar["Specular"] = 0.0
        shading = "DEFAULT_LIT"
        coat, coat_r = a["coat"], const(p.get("Coat Roughness"), 0.03, textures)
        if coat_gl and (p or a["diffuse"] or a["sss"] or base_gl):
            # glossy lobes on the Fresnel / Layer Weight side of a mix over a base (car paints): the clear coat, at
            # full weight - UE's coat applies the Fresnel the mix factor carried in Cycles
            gw = sum(w for _i, w, _m in coat_gl)
            coat = 1.0
            coat_r = sum(const(i.get("Roughness"), 0.1, textures) * w for i, w, _m in coat_gl) / max(1e-6, gw)
            s.notes.append("Fresnel-weighted glossy lobes as clear coat")
        elif (a["glossy"] and p and a["metallic"] >= 0.5
              and not any(k in s.texture for k in ("BaseColorTex", "RoughnessTex", "MetallicTex"))):
            # glossy lobes blended at a fixed weight over a metal: one metal of the weighted colour and roughness
            # (a clear coat's ~4% reflection would hide a mirror lobe of that weight)
            gw, pw = sum(w for _i, w, _m in a["glossy"]), a["p_weight"]
            gc = [sum(const(i.get("Color"), [1.0, 1.0, 1.0, 1.0], textures)[k] * w for i, w, _m in a["glossy"]) for k in range(3)]
            bc = s.vector["BaseColorTint"]
            s.vector["BaseColorTint"] = [(bc[k] * pw + gc[k]) / max(1e-6, pw + gw) for k in range(3)] + [1.0]
            gr = sum(const(i.get("Roughness"), 0.1, textures) * w for i, w, _m in a["glossy"])
            s.scalar["Roughness"] = min(1.0, (s.scalar.get("Roughness", 0.5) * pw + gr) / max(1e-6, pw + gw))
            s.notes.append("glossy lobes blended into the metal")
        elif a["glossy"] and (p or a["diffuse"] or a["sss"]):
            # glossy lobes blended over a base at a fixed weight: a clear coat of that weight
            gw = sum(w for _i, w, _m in a["glossy"])
            coat = max(coat, min(1.0, gw))
            coat_r = sum(const(i.get("Roughness"), 0.1, textures) * w for i, w, _m in a["glossy"]) / max(1e-6, gw)
            s.notes.append("glossy lobes as clear coat")
        if coat > 0.01:
            shading = "CLEAR_COAT"
            s.scalar["ClearCoat"] = coat
            s.scalar["ClearCoatRoughness"] = min(1.0, max(0.0, coat_r))  # Cycles clamps BSDF roughness to [0, 1]
        if a["translucent"] is not None and a["t_weight"] > 0.05:
            # Mix(Principled, Translucent): TwoSidedFoliage = diffuse reflection + Lambertian transmission
            shading = "TWO_SIDED_FOLIAGE"
            tw = a["t_weight"] / max(1e-6, a["t_weight"] + a["p_weight"])
            _color(s, "SubsurfaceTex", "SubsurfaceColor", a["translucent"].get("Color"), [1.0, 1.0, 1.0, 1.0], textures, tw)
            two_sided = True
        # emission (Principled emission and Emission lobes), Blender radiance -> UE units like the sky dome
        em_b, em_s = (p.get("Emission Color"), const(p.get("Emission Strength"), 0.0, textures)) if p else (None, 0.0)
        for ei, w in a["emission"]:
            em_b, em_s = ei.get("Color"), em_s + w * const(ei.get("Strength"), 1.0, textures)
        if em_s > 0.0 and em_b is not None:
            _color(s, "EmissionTex", "EmissionColor", em_b, [1.0, 1.0, 1.0, 1.0], textures, em_s * emission_scale)
        # coverage: Principled Alpha, a constant Transparent mix, or a texture cut-out mask
        blend = "OPAQUE"
        cover = 1.0 - min(1.0, a["transparent"])
        mask = a["mask"]
        alpha_b = a["alpha"] if isinstance(a["alpha"], dict) else None
        soft = None
        if mask is not None:
            _scalar(s, "Opacity", mask, 1.0, textures, cover, invert=mask.get("invert", False))
            soft = soft_fraction(mask, textures)
            if alpha_b is not None and "tex" in alpha_b:
                s.notes.append("alpha texture and cut-out mask: the mask is used")
        elif alpha_b is not None and "tex" in alpha_b:
            t = textures.get(alpha_b["tex"], {})
            if alpha_b["ch"] == "A" and (t.get("alpha_min") or 0.0) >= 0.9:
                s.scalar["Opacity"] = cover  # an opaque alpha channel: no coverage texture at all
            else:
                _scalar(s, "Opacity", alpha_b, 1.0, textures, cover)
                soft = soft_fraction(alpha_b, textures)
        else:
            cover *= const(alpha_b, 1.0, textures) if alpha_b is not None else 1.0
            s.scalar["Opacity"] = cover
        if soft is not None:
            blend = "MASKED" if soft < SOFT_BLEND else "TRANSLUCENT"
        elif cover < 0.999:
            blend = "TRANSLUCENT"
        s.overrides = dict(blend=blend, two_sided=two_sided, shading=shading, clip=0.5)
    s.notes = a["notes"] + s.notes
    s.two_sided = two_sided
    uv = desc.get("uv_coords")
    other = sorted({b["coords"] for b in bindings(desc) if b.get("coords") and uv and b["coords"] != uv})
    if other:
        s.notes.append("textures on other coordinates than the mesh UV0 (%s): sampled with UV0" % ", ".join(other))
    s.phys, s.phys_info = physics_surface(name, a, textures)
    return s


def physics_surface(name, a, textures):
    """Footstep / impact surface (PHYS) inferred from shading data; the material name only breaks ties between
    candidates the data cannot separate. Returns (choice, report row)."""
    p = a["principled"] or {}
    base = const(p.get("Base Color"), [0.5, 0.5, 0.5, 1.0], textures)
    sat = (max(base[:3]) - min(base[:3])) / max(1e-6, max(base[:3]))
    greenish = base[1] > 1.15 * base[0] and base[1] > 1.15 * base[2]
    if a["metallic"] >= 0.5 or (a["glossy"] and not p and not a["diffuse"]):
        cands, why = ["Metal"], "metallic"
    elif a["sheen"] > 0.02:
        # rough sheen: cloth, pile and turf share the microfibre layer (lawns and thatch carry 0.15-0.28)
        cands, why = ["Fabric", "RugPlush"] + (["LawnGrass"] if a["roughness"] >= 0.7 else []), "sheen"
    elif a["transmission"] >= TRANSMISSIVE:
        cands, why = ["Tile", "Quartz"], "transmissive (hard, smooth)"
    elif a["translucent"] is not None:
        cands, why = ["LawnGrass", "Fabric"], "thin translucent sheet"
    elif a["roughness"] < 0.35:
        cands, why = ["Tile", "Quartz", "WoodLVP", "Metal"], "smooth dielectric"
    elif greenish and a["roughness"] >= 0.5:
        cands, why = ["LawnGrass", "Fabric", "RugPlush"], "green and rough"
    elif a["roughness"] >= 0.7 and sat < 0.25:
        cands, why = ["Concrete", "RugPlush", "Fabric"], "rough and unsaturated"
    else:
        cands, why = ["WoodLVP", "Concrete", "Fabric", "RugPlush", "Tile"], "mid roughness"
    low = name.lower()
    by_name = next((pm for pm, keys in PHYS_KEYWORDS if any(kw in low for kw in keys)), None)
    if len(cands) == 1:
        choice, how = cands[0], "data"
    elif by_name in cands:
        choice, how = by_name, "data + name tie-break"
    else:
        choice, how = cands[0], ("data (name gave %s)" % by_name) if by_name else "data (first candidate)"
    row = dict(material=name, choice=choice, how=how, data=why, candidates=cands, name_keywords=by_name,
               differs_from_name=by_name is not None and by_name != choice,
               roughness=round(a["roughness"], 3), metallic=round(a["metallic"], 3),
               sheen=round(a["sheen"], 3), base=[round(x, 3) for x in base[:3]])
    return choice, row
