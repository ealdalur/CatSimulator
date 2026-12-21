"""Bake a Blender scene's display pipeline (view transform + look, exposure 0, gamma 1) into a 3D LUT strip.

The lattice is log2-shaped around mid grey: index i <-> scene-linear 0.18 * 2^(MIN_EV + (MAX_EV-MIN_EV) * i/(N-1)).
Layout (PNG, 16-bit RGB, N*N x N): x = b_index * N + r_index, y (from the top) = g_index.
The game's tonemapper (M_CatViewTransform) applies the same shaper, so its frames are graded exactly like
Cycles (validated to < 0.4 8-bit levels mean, < 1.2 p99, against Blender's own output).
"""
import json
import os

import bpy

N = 64
MIN_EV = -14.0
MAX_EV = 8.0


def bake(scene, out_dir, name="view_lut"):
    import numpy as np
    os.makedirs(out_dir, exist_ok=True)
    W, H = N * N, N
    img = bpy.data.images.new("__catsim_view_lut", W, H, alpha=False, float_buffer=True)
    for cs in ("Linear Rec.709", "Linear"):
        try:
            img.colorspace_settings.name = cs
            break
        except TypeError:
            continue
    lin = 0.18 * np.power(2.0, MIN_EV + (MAX_EV - MIN_EV) * (np.arange(N) / (N - 1)))
    px = np.zeros((H, W, 4), np.float32)
    px[:, :, 0] = np.tile(lin, N)[None, :]
    px[:, :, 2] = np.repeat(lin, N)[None, :]
    px[:, :, 1] = lin[::-1][:, None]          # Blender rows go bottom -> top: PNG row 0 (top) = g index 0
    px[..., 3] = 1.0
    img.pixels.foreach_set(px.ravel())
    vs = scene.view_settings
    saved = (vs.exposure, vs.gamma)
    vs.exposure, vs.gamma = 0.0, 1.0
    st = scene.render.image_settings
    prev = (st.file_format, st.color_mode, st.color_depth)
    st.file_format, st.color_mode, st.color_depth = "PNG", "RGB", "16"
    path = os.path.join(out_dir, name + ".png")
    img.save_render(path, scene=scene)
    st.file_format, st.color_mode, st.color_depth = prev
    vs.exposure, vs.gamma = saved
    bpy.data.images.remove(img)
    meta = dict(file=name + ".png", size=[W, H], n=N, min_ev=MIN_EV, max_ev=MAX_EV, mid_grey=0.18,
                layout="x = b_index*N + r_index, y (from top) = g_index",
                view_transform=vs.view_transform, look=vs.look, display=scene.display_settings.display_device,
                blender=bpy.app.version_string)
    with open(os.path.join(out_dir, name + ".json"), "w") as f:
        json.dump(meta, f, indent=1)
    return path, meta
