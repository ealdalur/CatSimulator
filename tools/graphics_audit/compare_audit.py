"""
Cat Simulator graphics audit - compare game captures against the Cycles references.

    blender -b --factory-startup --python tools/graphics_audit/compare_audit.py -- [--label <run label>]

Inputs  (UnrealCatSim/GraphicsAudit/):  scenes.json, Reference/<shot>.png, Game/Mode1_PathTracer/<shot>.png,
                                        Game/Mode2_Lumen/<shot>.png, Game/captures.json
Outputs (UnrealCatSim/GraphicsAudit/Report/):
    report.html / report.md      per-shot metrics for both modes, worst first, with images
    metrics.json                 machine-readable metrics
    Sheets/<shot>.png            rows: Reference | Mode 2 | Mode 1, then luminance diff, then dE2000 (half size)

Metrics (display-referred sRGB, i.e. what the player sees vs. what Cycles shows):
    ev         log2 of mean display-linear luminance ratio game/ref (+ = game brighter)
    dE / dE95  CIEDE2000 mean / 95th percentile (< 2 barely visible, > 10 clearly different)
    cast       mean (a*, b*) difference game - ref (colour cast; +a red, -a green, +b yellow, -b blue)
    ssim       structural similarity of L* (geometry / texture / shadow layout; 1 = identical)
    worst      tile (of a 4x3 grid) with the highest mean dE, and its dE
"""
import json
import math
import os
import sys
import time

import bpy
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, "..", ".."))
AUDIT = os.path.join(REPO, "UnrealCatSim", "GraphicsAudit")
REF = os.path.join(AUDIT, "Reference")
GAME = os.path.join(AUDIT, "Game")
OUT = os.path.join(AUDIT, "Report")
SHEETS = os.path.join(OUT, "Sheets")
MODES = [("mode2_lumen", "Mode2_Lumen", "Mode 2 (Lumen HWRT)"), ("mode1_pathtracer", "Mode1_PathTracer", "Mode 1 (Path tracer)")]


def argv_opts():
    a = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    o = {"label": time.strftime("%Y-%m-%d %H:%M")}
    for i in range(0, len(a) - 1, 2):
        o[a[i].lstrip("-")] = a[i + 1]
    return o


def load_rgb(path):
    im = bpy.data.images.load(path, check_existing=False)
    im.colorspace_settings.name = "Non-Color"
    w, h = im.size
    px = np.empty(w * h * im.channels, np.float32)
    im.pixels.foreach_get(px)
    ch = im.channels
    bpy.data.images.remove(im)
    return px.reshape(h, w, ch)[::-1, :, :3].copy()


def save_rgb(path, rgb):
    h, w = rgb.shape[:2]
    im = bpy.data.images.new("__out", w, h, alpha=False)
    im.colorspace_settings.name = "Non-Color"
    px = np.ones((h, w, 4), np.float32)
    px[..., :3] = np.clip(rgb[::-1], 0, 1)
    im.pixels.foreach_set(px.ravel())
    im.filepath_raw = path
    im.file_format = "PNG"
    im.save()
    bpy.data.images.remove(im)


def srgb_to_linear(c):
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def linear_to_lab(lin):
    M = np.array([[0.4124564, 0.3575761, 0.1804375], [0.2126729, 0.7151522, 0.0721750], [0.0193339, 0.1191920, 0.9503041]])
    xyz = lin @ M.T / np.array([0.95047, 1.0, 1.08883])
    f = np.where(xyz > 216 / 24389, np.cbrt(xyz), (24389 / 27 * xyz + 16) / 116)
    L = 116 * f[..., 1] - 16
    a = 500 * (f[..., 0] - f[..., 1])
    b = 200 * (f[..., 1] - f[..., 2])
    return np.stack([L, a, b], -1)


def ciede2000(lab1, lab2):
    L1, a1, b1 = lab1[..., 0], lab1[..., 1], lab1[..., 2]
    L2, a2, b2 = lab2[..., 0], lab2[..., 1], lab2[..., 2]
    C1, C2 = np.hypot(a1, b1), np.hypot(a2, b2)
    Cb = (C1 + C2) / 2
    G = 0.5 * (1 - np.sqrt(Cb ** 7 / (Cb ** 7 + 25 ** 7)))
    a1p, a2p = (1 + G) * a1, (1 + G) * a2
    C1p, C2p = np.hypot(a1p, b1), np.hypot(a2p, b2)
    h1p = np.degrees(np.arctan2(b1, a1p)) % 360
    h2p = np.degrees(np.arctan2(b2, a2p)) % 360
    dLp = L2 - L1
    dCp = C2p - C1p
    dh = h2p - h1p
    dh = np.where(C1p * C2p == 0, 0, np.where(dh > 180, dh - 360, np.where(dh < -180, dh + 360, dh)))
    dHp = 2 * np.sqrt(C1p * C2p) * np.sin(np.radians(dh) / 2)
    Lbp = (L1 + L2) / 2
    Cbp = (C1p + C2p) / 2
    hs = h1p + h2p
    hbp = np.where(C1p * C2p == 0, hs, np.where(np.abs(h1p - h2p) <= 180, hs / 2, np.where(hs < 360, (hs + 360) / 2, (hs - 360) / 2)))
    T = 1 - 0.17 * np.cos(np.radians(hbp - 30)) + 0.24 * np.cos(np.radians(2 * hbp)) + 0.32 * np.cos(np.radians(3 * hbp + 6)) \
        - 0.20 * np.cos(np.radians(4 * hbp - 63))
    dTh = 30 * np.exp(-((hbp - 275) / 25) ** 2)
    Rc = 2 * np.sqrt(Cbp ** 7 / (Cbp ** 7 + 25 ** 7))
    Sl = 1 + 0.015 * (Lbp - 50) ** 2 / np.sqrt(20 + (Lbp - 50) ** 2)
    Sc = 1 + 0.045 * Cbp
    Sh = 1 + 0.015 * Cbp * T
    Rt = -np.sin(np.radians(2 * dTh)) * Rc
    return np.sqrt((dLp / Sl) ** 2 + (dCp / Sc) ** 2 + (dHp / Sh) ** 2 + Rt * (dCp / Sc) * (dHp / Sh))


def box(x, r):
    """Mean filter with a (2r+1)^2 window (edge-clamped) via integral images."""
    p = np.pad(x, r + 1, mode="edge")
    c = p.cumsum(0).cumsum(1)
    k = 2 * r + 1
    s = c[k:, k:] - c[:-k, k:] - c[k:, :-k] + c[:-k, :-k]
    return s[:x.shape[0], :x.shape[1]] / (k * k)


def ssim(a, b, r=5):
    C1, C2 = (0.01 * 100) ** 2, (0.03 * 100) ** 2
    ma, mb = box(a, r), box(b, r)
    va = box(a * a, r) - ma * ma
    vb = box(b * b, r) - mb * mb
    cv = box(a * b, r) - ma * mb
    return ((2 * ma * mb + C1) * (2 * cv + C2)) / ((ma * ma + mb * mb + C1) * (va + vb + C2))


def heat(x, lo, hi):
    """0..1 -> perceptual-ish dark-blue/teal/yellow/red ramp."""
    t = np.clip((x - lo) / (hi - lo), 0, 1)[..., None]
    stops = np.array([[0.05, 0.05, 0.12], [0.10, 0.35, 0.55], [0.20, 0.70, 0.55], [0.95, 0.85, 0.25], [0.85, 0.15, 0.10]])
    idx = t * (len(stops) - 1)
    i0 = np.clip(np.floor(idx).astype(int), 0, len(stops) - 2)[..., 0]
    f = idx[..., 0] - i0
    return stops[i0] * (1 - f[..., None]) + stops[i0 + 1] * f[..., None]


def diverge(x, lim):
    """signed -> blue (negative) / black / orange (positive)."""
    t = np.clip(x / lim, -1, 1)[..., None]
    pos = np.array([1.0, 0.55, 0.1])
    neg = np.array([0.15, 0.45, 1.0])
    return np.where(t > 0, t * pos, -t * neg)


def tile_worst(de, nx=4, ny=3):
    h, w = de.shape
    best = (0, 0, -1.0)
    for j in range(ny):
        for i in range(nx):
            m = de[j * h // ny:(j + 1) * h // ny, i * w // nx:(i + 1) * w // nx].mean()
            if m > best[2]:
                best = (i, j, float(m))
    cols = ["left", "centre-left", "centre-right", "right"]
    rows = ["top", "middle", "bottom"]
    return "%s %s" % (rows[best[1]], cols[best[0]]), round(best[2], 2)


def compare(ref, game):
    if game.shape != ref.shape:
        # nearest resample to the reference size (should not happen: the runner enforces 1600x1200)
        ys = (np.arange(ref.shape[0]) * game.shape[0] / ref.shape[0]).astype(int)
        xs = (np.arange(ref.shape[1]) * game.shape[1] / ref.shape[1]).astype(int)
        game = game[ys][:, xs]
    lr, lg = srgb_to_linear(ref), srgb_to_linear(game)
    Yr = lr @ np.array([0.2126, 0.7152, 0.0722])
    Yg = lg @ np.array([0.2126, 0.7152, 0.0722])
    labr, labg = linear_to_lab(lr), linear_to_lab(lg)
    de = ciede2000(labr, labg)
    s = ssim(labr[..., 0], labg[..., 0])
    ev = math.log2(max(Yg.mean(), 1e-6) / max(Yr.mean(), 1e-6))
    dlog = np.log2(np.maximum(Yg, 1e-4) / np.maximum(Yr, 1e-4))
    worst_tile, worst_de = tile_worst(de)
    m = dict(ev=round(ev, 3), ev_median_px=round(float(np.median(dlog)), 3), dE=round(float(de.mean()), 2),
             dE95=round(float(np.percentile(de, 95)), 2), dE_gt10_pct=round(float((de > 10).mean() * 100), 1),
             cast_a=round(float((labg[..., 1] - labr[..., 1]).mean()), 2), cast_b=round(float((labg[..., 2] - labr[..., 2]).mean()), 2),
             ssim=round(float(s.mean()), 4), worst_tile=worst_tile, worst_tile_dE=worst_de)
    return m, de, dlog, game


def main():
    o = argv_opts()
    os.makedirs(SHEETS, exist_ok=True)
    scenes = json.load(open(os.path.join(AUDIT, "scenes.json")))
    caps = {}
    cp = os.path.join(GAME, "captures.json")
    if os.path.exists(cp):
        for c in json.load(open(cp)).get("captures", []):
            caps[(c["shot"], c["mode"])] = c
    rows = []
    for shot in scenes["shots"]:
        name = shot["name"]
        rp = os.path.join(REF, name + ".png")
        if not os.path.exists(rp):
            print("compare: no reference for", name)
            continue
        ref = load_rgb(rp)
        h, w = ref.shape[:2]
        tiles_top = [ref[::2, ::2]]
        blank = np.zeros((h // 2, w // 2, 3))
        tiles_mid = [blank]   # luminance difference (+/-2 EV)
        tiles_bot = [blank]   # CIEDE2000 (0..20)
        row = dict(shot=name, kind=shot["kind"], ev_exposure=shot["ev_exposure"], env_mode=shot.get("env_mode", ""), modes={})
        for key, folder, title in MODES:
            gp = os.path.join(GAME, folder, name + ".png")
            if not os.path.exists(gp):
                tiles_top.append(blank)
                tiles_mid.append(blank)
                tiles_bot.append(blank)
                continue
            m, de, dlog, game = compare(ref, load_rgb(gp))
            m.update({k: caps.get((name, key), {}).get(k) for k in ("pt_samples", "screen_percentage", "ev100")})
            row["modes"][key] = m
            tiles_top.append(game[::2, ::2])
            tiles_mid.append(diverge(dlog, 2.0)[::2, ::2])
            tiles_bot.append(heat(de, 0, 20)[::2, ::2])
        sheet = np.concatenate([np.concatenate(t, 1) for t in (tiles_top, tiles_mid, tiles_bot)], 0)
        save_rgb(os.path.join(SHEETS, name + ".png"), sheet)
        rows.append(row)
        print("compare %-34s %s" % (name, "  ".join("%s ev %+.2f dE %.1f ssim %.3f" % (k[:5], v["ev"], v["dE"], v["ssim"])
                                                      for k, v in row["modes"].items())))
    with open(os.path.join(OUT, "metrics.json"), "w") as f:
        json.dump(dict(label=o["label"], scenes=os.path.relpath(os.path.join(AUDIT, "scenes.json"), OUT), rows=rows), f, indent=1)
    write_reports(rows, o["label"])


def fmt_cast(m):
    a, b = m["cast_a"], m["cast_b"]
    parts = []
    if abs(a) >= 1.5:
        parts.append("%s %.1f" % ("red" if a > 0 else "green", abs(a)))
    if abs(b) >= 1.5:
        parts.append("%s %.1f" % ("yellow" if b > 0 else "blue", abs(b)))
    return ", ".join(parts) or "-"


def write_reports(rows, label):
    def worst(r):
        return max((m["dE"] for m in r["modes"].values()), default=0)
    rows = sorted(rows, key=worst, reverse=True)
    # summary
    summ = []
    for key, _f, title in MODES:
        ms = [r["modes"][key] for r in rows if key in r["modes"]]
        if ms:
            summ.append((title, len(ms), np.mean([m["dE"] for m in ms]), np.mean([abs(m["ev"]) for m in ms]),
                         np.mean([m["ssim"] for m in ms]), sum(1 for m in ms if m["dE"] > 8)))
    md = ["# Cat Simulator graphics audit", "", "Run: %s  " % label,
          "Reference: Blender Cycles (scene settings, AgX view transform) - Game: UE 5.9 -dx12, 1600x1200.", "",
          "| Mode | shots | mean dE2000 | mean abs EV | mean SSIM | shots dE > 8 |", "|---|---|---|---|---|---|"]
    for t, n, de, ev, ss, bad in summ:
        md.append("| %s | %d | %.2f | %.2f | %.3f | %d |" % (t, n, de, ev, ss, bad))
    md += ["", "| Shot | Mode | EV | dE | dE95 | >10 % | cast | SSIM | worst tile |", "|---|---|---|---|---|---|---|---|---|"]
    for r in rows:
        for key, _f, title in MODES:
            m = r["modes"].get(key)
            if m:
                md.append("| %s | %s | %+.2f | %.1f | %.1f | %.1f | %s | %.3f | %s (%.1f) |" % (
                    r["shot"], title.split(" (")[0], m["ev"], m["dE"], m["dE95"], m["dE_gt10_pct"], fmt_cast(m), m["ssim"],
                    m["worst_tile"], m["worst_tile_dE"]))
    with open(os.path.join(OUT, "report.md"), "w") as f:
        f.write("\n".join(md) + "\n")
    h = ["<!doctype html><meta charset=utf-8><title>Cat Simulator graphics audit</title>",
         "<style>body{font:14px system-ui;background:#16171a;color:#ddd;margin:24px}table{border-collapse:collapse;margin:8px 0}"
         "td,th{padding:3px 8px;border-bottom:1px solid #333;text-align:right}th{color:#9ab}td:first-child,th:first-child{text-align:left}"
         ".bad{color:#f77}.ok{color:#8d8}img{width:100%;max-width:1600px;border:1px solid #333}h2{margin-top:36px}"
         ".cap{color:#999;font-size:12px}</style>",
         "<h1>Cat Simulator graphics audit</h1><p>Run: %s. Reference = Blender Cycles with the scene's own settings and "
         "AgX view transform; game = UE 5.9 (-dx12) at 1600x1200.</p>" % label,
         "<p class=cap>Sheets: columns Reference | Mode 2 (Lumen HWRT) | Mode 1 (Path tracer); row 1 images, row 2 "
         "luminance difference (blue = game darker, orange = brighter, +/-2 EV), row 3 CIEDE2000 (0..20).</p>",
         "<table><tr><th>Mode</th><th>shots</th><th>mean dE2000</th><th>mean |EV|</th><th>mean SSIM</th><th>shots dE&gt;8</th></tr>"]
    for t, n, de, ev, ss, bad in summ:
        h.append("<tr><td>%s</td><td>%d</td><td>%.2f</td><td>%.2f</td><td>%.3f</td><td>%d</td></tr>" % (t, n, de, ev, ss, bad))
    h.append("</table>")
    for r in rows:
        h.append("<h2>%s <span class=cap>(%s, camera EV %+.2f, %s)</span></h2><table><tr><th>mode</th><th>EV</th><th>dE</th>"
                 "<th>dE95</th><th>&gt;10 %%</th><th>cast</th><th>SSIM</th><th>worst tile</th></tr>" % (
                     r["shot"], r["kind"], r["ev_exposure"], r["env_mode"]))
        for key, _f, title in MODES:
            m = r["modes"].get(key)
            if not m:
                continue
            cls = "bad" if m["dE"] > 8 or abs(m["ev"]) > 0.5 else "ok"
            h.append("<tr class=%s><td>%s</td><td>%+.2f</td><td>%.1f</td><td>%.1f</td><td>%.1f</td><td>%s</td><td>%.3f</td><td>%s (%.1f)</td></tr>" % (
                cls, title, m["ev"], m["dE"], m["dE95"], m["dE_gt10_pct"], fmt_cast(m), m["ssim"], m["worst_tile"], m["worst_tile_dE"]))
        h.append("</table><img loading=lazy src='Sheets/%s.png'>" % r["shot"])
    with open(os.path.join(OUT, "report.html"), "w", encoding="utf-8") as f:
        f.write("\n".join(h))
    print("compare: report ->", os.path.join(OUT, "report.html"))


main()
