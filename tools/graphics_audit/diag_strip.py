"""Side-by-side strip: python strip.py out.png W img1 img2 ... (each resized to width W, horizontally joined)."""
import sys
import numpy as np
import OpenImageIO as oiio

args = sys.argv[sys.argv.index('--') + 1:]
out, W, imgs = args[0], int(args[1]), args[2:]
tiles = []
for p in imgs:
    b = oiio.ImageBuf(p)
    s = b.spec()
    h = int(round(W * s.height / s.width))
    r = oiio.ImageBufAlgo.resize(b, roi=oiio.ROI(0, W, 0, h, 0, 1, 0, 3))
    tiles.append(np.asarray(r.get_pixels(oiio.FLOAT))[..., :3])
H = max(t.shape[0] for t in tiles)
canvas = np.ones((H, W * len(tiles) + 6 * (len(tiles) - 1), 3), np.float32)
x = 0
for t in tiles:
    canvas[:t.shape[0], x:x + W] = t
    x += W + 6
ob = oiio.ImageBuf(oiio.ImageSpec(canvas.shape[1], canvas.shape[0], 3, oiio.UINT8))
ob.set_pixels(oiio.ROI(0, canvas.shape[1], 0, canvas.shape[0], 0, 1, 0, 3), canvas)
ob.write(out)
print('STRIP', out)
