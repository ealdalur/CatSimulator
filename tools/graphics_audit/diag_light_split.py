"""Sun / sky light decomposition: Cycles vs Lumen vs path tracer, per interior shot.

    python -I diag_light_split.py <GraphicsAudit> <shot,shot,...> [mat]

With "mat", each shot also lists its largest materials (by pixel count) with Lumen / PT EV vs Cycles per light.

Needs Reference_sun / Reference_sky (render_cycles_reference.py --light sun|sky --out ...), the Cycles ID maps
(CyclesIDs/) and the game captures: Game/Mode2_Lumen + Game/Mode1_PathTracer (full) and
Game/Diagnostics/Variants/{sun,sky,pt_sun,pt_sky} (-CatGfxVariants with cat.light.sun / cat.light.sky).
Game PNGs are display-referred; they are taken back to linear luminance through the grey axis of the baked view
LUT. Cycles uses its scene-linear EXR times 2^ev_exposure from scenes.json (the game exposure applies the same EV). Glass and unidentified pixels
are excluded, so the numbers describe the room surfaces.
"""
import sys, os, json
import numpy as np
import OpenImageIO as oiio

A, SHOTS = sys.argv[1], sys.argv[2].split(',')
BY_MAT = len(sys.argv) > 3 and sys.argv[3] == 'mat'
lut = json.load(open(os.path.join(A, 'ViewTransform', 'view_lut.json')))
N, MIN_EV, MAX_EV = lut['n'], lut['min_ev'], lut['max_ev']
L = np.asarray(oiio.ImageBuf(os.path.join(A, 'ViewTransform', 'view_lut.png')).get_pixels(oiio.FLOAT))[..., :3]
grey = np.array([L[i, i * N + i] for i in range(N)]) @ np.array([0.2126, 0.7152, 0.0722])
lin = 0.18 * np.power(2.0, MIN_EV + (MAX_EV - MIN_EV) * np.arange(N) / (N - 1))
W3 = np.array([0.2126, 0.7152, 0.0722])
# Cycles EXRs are scene-linear without the camera EV; the game exposure applies it (exposure = 2^ev / k).
EV = {sc['name']: sc.get('ev_exposure', 0.0) for sc in json.load(open(os.path.join(A, 'scenes.json')))['shots']}


def read(p):
    return np.asarray(oiio.ImageBuf(p).get_pixels(oiio.FLOAT))[..., :3]


def game_lin(p):
    d = read(p) @ W3
    return np.exp(np.interp(d, grey, np.log(lin)))


def ids(shot):
    inp = oiio.ImageInput.open(os.path.join(A, 'CyclesIDs', shot + '.exr')); parts = []; si = 0
    while inp.seek_subimage(si, 0):
        sp = inp.spec(); parts.append((sp, np.asarray(inp.read_image(si, 0, 0, sp.nchannels, 'float')))); si += 1
    s0 = parts[0][0]
    for sp, px in parts:
        ci = [i for i, n in enumerate(sp.channelnames) if 'CryptoMaterial00' in n]
        if ci:
            for spp in (sp, s0):
                for at in spp.extra_attribs:
                    if at.name.endswith('/name') and str(at.value).endswith('CryptoMaterial'):
                        man = json.loads(spp.getattribute(at.name[:-5] + '/manifest'))
            inv = {int(h, 16): n for n, h in man.items()}
            return np.vectorize(lambda b: inv.get(int(b), '-'), otypes=[object])(px[..., ci[0]].astype(np.float32).view(np.uint32))


def down(y, H, W):
    h, w = y.shape
    return y[:H * (h // H), :W * (w // W)].reshape(H, h // H, W, w // W).mean(axis=(1, 3))


V = os.path.join(A, 'Game', 'Diagnostics', 'Variants')
print('%-30s %-5s %8s %8s %8s   %6s %6s' % ('shot', 'light', 'Cycles', 'Lumen', 'PT', 'L EV', 'PT EV'))
for s in SHOTS:
    shot = next((f[:-4] for f in os.listdir(os.path.join(A, 'Reference')) if f.startswith(s) and f.endswith('.png')), None)
    if shot is None or not os.path.exists(os.path.join(A, 'CyclesIDs', shot + '.exr')):
        print(s, 'no Cycles ID map'); continue
    ma = ids(shot); H, W = ma.shape
    mask = np.vectorize(lambda m: m != '-' and 'glass' not in m.lower() and 'mirror' not in m.lower())(ma)
    srcs = {'full': (os.path.join(A, 'Reference', shot + '.exr'), os.path.join(A, 'Game', 'Mode2_Lumen', shot + '.png'), os.path.join(A, 'Game', 'Mode1_PathTracer', shot + '.png')),
            'sun': (os.path.join(A, 'Reference_sun', shot + '.exr'), os.path.join(V, 'sun', shot + '.png'), os.path.join(V, 'pt_sun', shot + '.png')),
            'sky': (os.path.join(A, 'Reference_sky', shot + '.exr'), os.path.join(V, 'sky', shot + '.png'), os.path.join(V, 'pt_sky', shot + '.png'))}
    per = {}
    for k, (c, l, p) in srcs.items():
        if not all(os.path.exists(x) for x in (c, l, p)):
            print(s, k, 'missing'); continue
        cy = down(read(c) @ W3, H, W) * 2.0 ** EV[shot]; ly = down(game_lin(l), H, W); py = down(game_lin(p), H, W)
        mc, ml, mp = cy[mask].mean(), ly[mask].mean(), py[mask].mean()
        print('%-30s %-5s %8.4f %8.4f %8.4f   %+6.2f %+6.2f' % (shot[:30], k, mc, ml, mp, np.log2(ml / mc), np.log2(mp / mc)))
        per[k] = (cy, ly, py)
    if BY_MAT and per:
        names, counts = np.unique(ma[mask], return_counts=True)
        print('    %-34s %6s  %s' % ('material', 'px%', '  '.join('%-13s' % ('%s L/PT EV' % k) for k in per)))
        for i in np.argsort(-counts)[:12]:
            m = ma == names[i]; row = []
            for k, (cy, ly, py) in per.items():
                mc = max(cy[m].mean(), 1e-6)
                row.append('%+5.2f %+5.2f  ' % (np.log2(max(ly[m].mean(), 1e-6) / mc), np.log2(max(py[m].mean(), 1e-6) / mc)))
            print('    %-34s %5.1f%%  %s' % (names[i][:34], 100.0 * counts[i] / m.size, ''.join(row)))
