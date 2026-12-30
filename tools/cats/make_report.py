"""Build the before/after HTML comparison report for the improved cats.

    blender -b --python tools/cats/make_report.py -- <before_dir> <after_dir> <report_dir>

before_dir / after_dir hold <cat>/view_*.png, <cat>/clip_*.png and metrics/<cat>.json (from the render and metrics
scripts).  The reference photos are read from ./Models/Cats/cat_references and only downscaled copies are written."""
import bpy
import os
import sys
import json
import html

a = sys.argv[sys.argv.index("--") + 1:]
BEFORE, AFTER, OUT = [os.path.abspath(x) for x in a[:3]]
REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
REFS = os.path.join(REPO, "Models", "Cats", "cat_references")
V2 = os.path.join(REPO, "Models", "Cats_v2")
IMG = os.path.join(OUT, "img")
CATS = ["cheezit", "oreo", "tokoyami"]
TITLE = {"cheezit": "Cheezit", "oreo": "Oreo", "tokoyami": "Tokoyami"}
PHOTOS = {"cheezit": ["cheezit2.jpg", "cheezit3.jpg", "cheezit4.jpg", "cheezit.jpg"],
          "oreo": ["oreo2.jpg", "oreo.jpg", "oreo_face.jpg", "oreo3.jpg"],
          "tokoyami": ["tokoyami.jpg"]}
VIEWS = ["front", "three_quarter", "side", "back", "top", "head"]
CLIPS = ["Idle_Stand", "Idle_Sit", "Idle_Loaf", "Stretch_BackArch", "Walk", "Trot", "Gallop_Run", "Crouch_Idle", "Crouch_Stalk",
         "Jump_Anticipation", "Jump_Takeoff", "Jump_Apex_Glide", "Jump_Land_Absorb", "Ledge_Mantle_Pullup", "Swipe_Left_Paw",
         "Swipe_Right_Paw", "Sniff_Forward", "Head_Bonk_Rub", "Cuddle_Curl_Together", "Fight_Arch_Hiss", "Fight_Swipe_Combo_LR",
         "Fight_Lunge_Pounce", "Fight_Dodge_Hop", "Fight_Tumble_Knockdown", "Dance_01_Bipedal_Groove",
         "Dance_02_Catwalk_Shuffle", "Dance_03_Headspin_Breakdance"]
SIT_TAGS = ["front", "q", "back", "left"]


def to_jpg(src, dst, max_px=800, quality=86):
    """Downscaled JPEG copy (source untouched)."""
    if not os.path.exists(src):
        return None
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    im = bpy.data.images.load(src, check_existing=False)
    w, h = im.size
    s = min(1.0, max_px / float(max(w, h)))
    if s < 1.0:
        im.scale(max(1, int(w * s)), max(1, int(h * s)))
    sc = bpy.context.scene
    sc.render.image_settings.file_format = "JPEG"
    sc.render.image_settings.quality = quality
    sc.render.image_settings.color_mode = "RGB"
    im.save_render(dst, scene=sc)
    bpy.data.images.remove(im)
    return os.path.relpath(dst, OUT).replace("\\", "/")


def clip_frames(d, cat, clip):
    fs = sorted(f for f in os.listdir(os.path.join(d, cat)) if f.startswith("clip_%s_f" % clip) and f[len("clip_%s_f" % clip):-4].isdigit())
    return fs


def load_metrics(d, cat):
    p = os.path.join(d, "metrics", cat + ".json")
    return json.load(open(p)) if os.path.exists(p) else {}


bpy.context.scene.view_settings.view_transform = "Standard"
H = []
H.append("""<!doctype html><html><head><meta charset="utf-8"><title>Cat models: before / after</title>
<style>
body{font-family:Segoe UI,Arial,sans-serif;margin:24px;max-width:1500px;color:#222;background:#fafafa}
h1{margin-bottom:4px} h2{border-bottom:2px solid #ccc;padding-bottom:4px;margin-top:40px} h3{margin-top:28px}
.row{display:flex;gap:8px;flex-wrap:wrap;align-items:flex-start} .row img{border:1px solid #ccc;background:#fff}
figure{margin:0} figcaption{font-size:12px;color:#555;text-align:center}
table{border-collapse:collapse;font-size:13px;margin:8px 0} td,th{border:1px solid #ccc;padding:3px 7px;text-align:right}
th{background:#eee} td.l,th.l{text-align:left} .good{background:#e3f4e3} .bad{background:#fbe3e3}
.pair{display:grid;grid-template-columns:150px 1fr 1fr;gap:6px;align-items:center;margin:4px 0}
.pair .lab{font-size:13px;font-weight:600} .tag{display:inline-block;font-size:11px;padding:1px 6px;border-radius:8px;background:#ddd;margin-left:6px}
.note{background:#fff8e0;border:1px solid #e8d48a;padding:8px 12px;border-radius:4px}
</style></head><body>
<h1>Cat models &mdash; before / after</h1>
<p>Rendered in Blender Cycles with one fixed studio setup (grey floor, key / fill / rim area lights, 70&nbsp;mm lens, AgX).
Camera angles and clip times are identical for <b>before</b> (<code>Models/Cats/*.glb</code>, untouched) and <b>after</b>
(<code>Models/Cats_v2/*.glb</code>). Reference photos are from <code>Models/Cats/cat_references</code>.</p>
""")

# ---- summary of what changed
H.append("<h2>What changed</h2>")
H.append("""<table><tr><th class=l>Area</th><th class=l>Change</th><th class=l>How (data-driven)</th></tr>
<tr><td class=l>Likeness: coat</td><td class=l>Cheezit: warm apricot-cream instead of near-white, mackerel rings on the legs and tail, cream ruff / chest / belly, white muzzle.
Oreo: warm brown-grey <i>ticked</i> tabby instead of cold grey/black zebra bands; finer broken mackerel stripes, dorsal line, ringed tail with black tip,
white forehead blaze, forehead "M" lines, dark eyeliner, muted cream-orange hip patch.
Tokoyami: brown-black coat with visible fur and a rusty sheen on the back and head (as in the sunlit photo), dark inner ears, white throat patch plus the small chest locket.</td>
<td class=l>A per-texel map of the rest-pose 3D position, normal and skin-weight regions is baked into the coat UV layout. Patterns are placed in 3D (rings around the leg / tail axis,
stripes perpendicular to the spine, masks from the eye and nose landmarks). The original fur-strand detail is kept by multiplying with the original texture's high-pass.</td></tr>
<tr><td class=l>Likeness: eyes</td><td class=l>Cheezit golden amber, Oreo hazel-gold with a faint green inner ring (oreo_face.jpg), Tokoyami pale chartreuse.</td>
<td class=l>Iris recoloured keeping the original iris structure, pupil and glint.</td></tr>
<tr><td class=l>Anatomy</td><td class=l>Less stick-like legs (Cheezit +50% fore / +30% hind cross-section for the long coat; Oreo / Tokoyami +10&ndash;16%), fuller lower belly instead of a greyhound tuck,
slightly wider trunk, Cheezit neck ruff and fuller plume tail, Oreo / Tokoyami slightly larger ears (Tokoyami most, per tokoyami.jpg).</td>
<td class=l>Vertex offsets in the bind pose, driven by the skin weights (radial scale around each bone's axis), then smoothed over the welded mesh so weight borders blend.
Skeleton, bind matrices, UVs and topology are unchanged; paws stay on Z=0.</td></tr>
<tr><td class=l>Poses</td><td class=l>Idle_Sit: Cheezit and Tokoyami wrap the tail around the side to the front paws (cheezit2.jpg); Oreo lays it out behind and to the side (oreo2.jpg).</td>
<td class=l>Tail chain aimed along a floor path with the real bone lengths, with a living tip flick.</td></tr>
<tr><td class=l>Movement</td><td class=l>No body parts sinking into the floor (loaf, sit, crouch, swipes, tumble, ...), paws planted flat; loop seams smoothed (Walk, Crouch_Stalk, Gallop, Dance_02 hitches);
breathing, ear swivels / flicks and tail-tip life on the idles (Idle_Sit, Idle_Loaf, Cuddle; light on Idle_Stand).</td>
<td class=l>Per-frame floor test on the skinned mesh; pelvis lift + analytic two-bone leg IK that keeps each paw's world orientation. Periodic layers have whole cycles per loop.</td></tr>
<tr><td class=l>Dances</td><td class=l>Dance_01 (Cheezit): "raise the roof" alternating paw pumps, head bob on the beat, shoulder roll, tail swish, ear flicks.
Dance_02 (Oreo): runway hip sway with counter-swaying shoulders, head bob, S-wave down the tail. Dance_03 (Tokoyami): scissor / windmill leg kicks and a whipping tail during the spin.</td>
<td class=l>Groove layers added on top of the original choreography; 4 beats per 1.6 s loop.</td></tr>
<tr><td class=l>Cleanup</td><td class=l>Removed the stray 2&nbsp;m <code>Icosphere</code> helper mesh from each GLB.</td><td class=l></td></tr>
</table>
<p class=note><b>Unchanged contract:</b> 31-bone <code>GeneralSkeleton</code> (same rest pose and inverse bind matrices), the same 27 clip names and durations at 30&nbsp;fps,
loops still loop, locomotion still in place, material slots Coat / Eye / Whisker (+ Cheezit FurCards), texture names and sizes. Checked by a GLB-to-GLB comparison.</p>
""")

# ---- per-cat likeness
for cat in CATS:
    H.append("<h2>%s</h2>" % TITLE[cat])
    H.append("<h3>Reference photos</h3><div class=row>")
    for p in PHOTOS[cat]:
        r = to_jpg(os.path.join(REFS, p), os.path.join(IMG, "ref", p), 520)
        if r:
            H.append('<figure><img src="%s" height=300><figcaption>%s</figcaption></figure>' % (r, html.escape(p)))
    H.append("</div>")
    H.append("<h3>Model views</h3>")
    for v in VIEWS:
        b = to_jpg(os.path.join(BEFORE, cat, "view_%s.png" % v), os.path.join(IMG, "before", cat, "view_%s.jpg" % v), 560)
        f = to_jpg(os.path.join(AFTER, cat, "view_%s.png" % v), os.path.join(IMG, "after", cat, "view_%s.jpg" % v), 560)
        H.append('<div class=pair><div class=lab>%s</div><figure><img src="%s" width=100%%><figcaption>before</figcaption></figure>'
                 '<figure><img src="%s" width=100%%><figcaption>after</figcaption></figure></div>' % (v.replace("_", " "), b, f))
    H.append("<h3>Idle_Sit (character-select pose)</h3>")
    for t in SIT_TAGS:
        b = to_jpg(os.path.join(BEFORE, cat, "clip_Idle_Sit_f00_%s.png" % t), os.path.join(IMG, "before", cat, "sit_%s.jpg" % t), 560)
        f = to_jpg(os.path.join(AFTER, cat, "clip_Idle_Sit_f00_%s.png" % t), os.path.join(IMG, "after", cat, "sit_%s.jpg" % t), 560)
        if b and f:
            H.append('<div class=pair><div class=lab>sit &ndash; %s</div><figure><img src="%s" width=100%%><figcaption>before</figcaption></figure>'
                     '<figure><img src="%s" width=100%%><figcaption>after</figcaption></figure></div>' % (t, b, f))
    # textures
    H.append("<h3>Coat texture (UV atlas)</h3><div class=row>")
    tb = os.path.join(BEFORE, "..", "tex", "%s__%s_albedo.png" % (cat, cat))
    ta = os.path.join(AFTER, "..", "tex_after", "%s__%s_albedo.png" % (cat, cat))
    for lab, p in (("before", tb), ("after", ta)):
        r = to_jpg(p, os.path.join(IMG, lab, cat, "albedo.jpg"), 520)
        if r:
            H.append('<figure><img src="%s" width=380><figcaption>%s</figcaption></figure>' % (r, lab))
    H.append("</div>")

# ---- all clips
H.append("<h2>All 27 animations</h2><p>Three moments per clip (start, 1/3, 2/3), camera 55&deg; off the face. Left block: before, right block: after.</p>")
for cat in CATS:
    H.append("<h3>%s</h3>" % TITLE[cat])
    for clip in CLIPS:
        fb = clip_frames(BEFORE, cat, clip)
        fa = clip_frames(AFTER, cat, clip)
        H.append('<div class=pair><div class=lab>%s</div><div class=row>' % clip)
        for f in fb:
            r = to_jpg(os.path.join(BEFORE, cat, f), os.path.join(IMG, "before", cat, f[:-4] + ".jpg"), 300)
            H.append('<img src="%s" width=32%%>' % r)
        H.append('</div><div class=row>')
        for f in fa:
            r = to_jpg(os.path.join(AFTER, cat, f), os.path.join(IMG, "after", cat, f[:-4] + ".jpg"), 300)
            H.append('<img src="%s" width=32%%>' % r)
        H.append("</div></div>")

# ---- metrics
H.append("""<h2>Animation measurements</h2>
<p>Measured on the skinned mesh at every 30&nbsp;fps key (whiskers excluded, they bend). <b>Sink</b> = deepest point below the floor (cm),
<b>frames</b> = frames with any part more than 3&nbsp;mm below the floor, <b>seam</b> = velocity jump across the loop wrap
(largest change of a bone channel between the last and first step; lower is smoother).</p>""")
for cat in CATS:
    mb, ma = load_metrics(BEFORE, cat), load_metrics(AFTER, cat)
    if not mb or not ma:
        continue
    H.append("<h3>%s</h3><table><tr><th class=l>clip</th><th>sink before</th><th>sink after</th><th>frames before</th><th>frames after</th>"
             "<th>seam before</th><th>seam after</th></tr>" % TITLE[cat])
    for clip in CLIPS:
        b, f = mb.get(clip), ma.get(clip)
        if not b or not f:
            continue
        n = b["frames"][1] - b["frames"][0] + 1
        sb, sa = max(0.0, -b["min_z_cm"]), max(0.0, -f["min_z_cm"])
        cls = "good" if sa + 0.05 < sb else ("bad" if sa > sb + 0.05 else "")
        sm = lambda v: "&ndash;" if v is None else "%.3f" % v
        cs = ""
        if b["loop_vel_seam"] is not None:
            cs = "good" if f["loop_vel_seam"] < b["loop_vel_seam"] * 0.8 else ("bad" if f["loop_vel_seam"] > b["loop_vel_seam"] * 1.25 + 0.003 else "")
        H.append("<tr><td class=l>%s</td><td>%.2f</td><td class=%s>%.2f</td><td>%d/%d</td><td class=%s>%d/%d</td><td>%s</td><td class=%s>%s</td></tr>"
                 % (clip, sb, cls, sa, b["penetration_frames"], n, cls, f["penetration_frames"], n, sm(b["loop_vel_seam"]), cs, sm(f["loop_vel_seam"])))
    H.append("</table>")
    ch = os.path.join(V2, cat + "_changes.json")
    if os.path.exists(ch):
        d = json.load(open(ch))
        s = d.get("shape", {})
        H.append("<p>Shape: max vertex offset %.2f cm, mean %.3f cm; rest bounds %s &rarr; %s (m).</p>"
                 % (s.get("max_disp_cm", 0), s.get("mean_disp_cm", 0), s.get("bounds_before"), s.get("bounds_after")))

H.append("""<h2>Limits and open points</h2><ul>
<li>The three cats share one base mesh and UV layout; shape changes are offsets on that mesh (no new topology). A sculpted, higher-poly mesh or UE Groom fur
would be the next step for the long-haired Cheezit; the profile data asset already allows swapping it in.</li>
<li>Cheezit's fur cards use one shared strand texture, so they can only carry one colour; they were tinted pale apricot-cream so their rows don't read as stripes over the cream chest.</li>
<li>In-game the coat uses the Unreal Cloth master (sheen approximation), so colours will differ slightly from these Cycles renders; the game still loads the original models
until the build is pointed at <code>Models/Cats_v2</code>.</li>
<li>Whisker tips can still touch the floor in lying poses (they are excluded from the floor test because they would bend).</li>
</ul>
<p>Regenerate: <code>blender -b --python tools/cats/improve_cats.py -- &lt;cat&gt; Models/Cats/&lt;cat&gt;.glb Models/Cats_v2/&lt;cat&gt;.glb</code>.</p>
</body></html>""")
os.makedirs(OUT, exist_ok=True)
with open(os.path.join(OUT, "index.html"), "w", encoding="utf-8") as fh:
    fh.write("\n".join(H))
print("REPORT", os.path.join(OUT, "index.html"))
