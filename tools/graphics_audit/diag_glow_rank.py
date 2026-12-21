"""Rank (object, material) pairs by Lumen-vs-Cycles brightness excess using Cryptomatte ID renders."""
import sys, os, json, struct, glob
import numpy as np
import OpenImageIO as oiio

args = sys.argv[sys.argv.index('--') + 1:]
ids_dir, audit, out_json = args[0], args[1], args[2]
MODE = {'L': args[3] if len(args) > 3 else 'Game/Mode2_Lumen', 'P': 'Game/Mode1_PathTracer', 'C': 'Reference'}


def read(path):
    inp = oiio.ImageInput.open(path)
    spec = inp.spec()
    px = inp.read_image(0, 0, 0, spec.nchannels, 'float')
    inp.close()
    return spec, np.asarray(px)


def lum_png(path, W, H):
    _, a = read(path)
    a = a[..., :3]
    lin = np.where(a <= 0.04045, a / 12.92, ((a + 0.055) / 1.055) ** 2.4)
    y = lin @ np.array([0.2126, 0.7152, 0.0722])
    h, w = y.shape
    fy, fx = h // H, w // W
    return y[:H * fy, :W * fx].reshape(H, fy, W, fx).mean(axis=(1, 3))


def crypto(spec, px, layer, mspec):
    names = list(spec.channelnames)
    ci = [i for i, n in enumerate(names) if (layer + '00') in n]
    idc = px[..., ci[0]].astype(np.float32)
    man = None
    for sp in (spec, mspec):
        for a in sp.extra_attribs:
            if a.name.endswith('/name') and str(a.value).endswith(layer):
                man = json.loads(sp.getattribute(a.name[:-5] + '/manifest'))
    inv = {int(h, 16): n for n, h in man.items()}
    bits = idc.view(np.uint32)
    return np.vectorize(lambda b: inv.get(int(b), '-'), otypes=[object])(bits)


rows = []
for exr in sorted(glob.glob(os.path.join(ids_dir, '*.exr'))):
    shot = os.path.splitext(os.path.basename(exr))[0]
    inp = oiio.ImageInput.open(exr)
    parts = {}
    si = 0
    while inp.seek_subimage(si, 0):
        sp = inp.spec()
        parts[si] = (sp, np.asarray(inp.read_image(si, 0, 0, sp.nchannels, 'float')))
        si += 1
    inp.close()
    spec0 = parts[0][0]
    H, W = spec0.height, spec0.width

    def find(layer):
        for sp, a in parts.values():
            if any((layer + '00') in n for n in sp.channelnames):
                return crypto(sp, a, layer, spec0)
    ob = find('CryptoObject')
    ma = find('CryptoMaterial')
    Y = {}
    for k, d in MODE.items():
        p = os.path.join(audit, d, shot + '.png')
        if not os.path.exists(p):
            break
        Y[k] = lum_png(p, W, H)
    if len(Y) < 3:
        continue
    keys = np.char.add(np.char.add(ob.astype(str), '|'), ma.astype(str))
    for key in np.unique(keys):
        m = keys == key
        n = int(m.sum())
        if n < 12:
            continue
        c, l, p = (float(Y[k][m].mean()) for k in 'CLP')
        rows.append(dict(shot=shot, key=str(key), n=n, C=c, L=l, P=p,
                         evL=float(np.log2((l + 1e-4) / (c + 1e-4))), evP=float(np.log2((p + 1e-4) / (c + 1e-4)))))
json.dump(rows, open(out_json, 'w'), indent=0)
sel = [r for r in rows if r['evL'] > 0.6 and r['evL'] - r['evP'] > 0.5]
sel.sort(key=lambda r: -(r['evL'] - max(r['evP'], 0)) * r['n'] ** 0.5)
print('GLOW candidates (Lumen brighter than Cycles, PT not):', len(sel))
for r in sel[:80]:
    print('G %-32s %-60s n=%5d  L%+.2f  P%+.2f EV' % (r['shot'][:32], r['key'][:60], r['n'], r['evL'], r['evP']))
