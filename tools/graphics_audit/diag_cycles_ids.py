"""Cycles 1-spp Cryptomatte object+material ID renders of every audit shot (blend opened read-only, never saved)."""
import bpy, json, sys, math, os
from mathutils import Vector, Matrix


@bpy.app.handlers.persistent
def _forbid_save(*_a):
    raise RuntimeError("saving forbidden")


bpy.app.handlers.save_pre.append(_forbid_save)
args = sys.argv[sys.argv.index('--') + 1:]
scenes_path, out_dir, W = args[0], args[1], int(args[2])
only = args[3].split(',') if len(args) > 3 and args[3] else None
shots = json.load(open(scenes_path))['shots']
sc = bpy.context.scene
sc.render.engine = 'CYCLES'
cy = sc.cycles
cy.samples = 1
cy.use_adaptive_sampling = False
cy.use_denoising = False
cy.max_bounces = 0
cy.diffuse_bounces = cy.glossy_bounces = cy.transmission_bounces = cy.volume_bounces = cy.transparent_max_bounces = 0
sc.render.use_persistent_data = True
sc.render.filter_size = 0.01
vl = sc.view_layers[0]
for v in sc.view_layers:
    v.use = (v == vl)
vl.use_pass_cryptomatte_object = True
vl.use_pass_cryptomatte_material = True
vl.pass_cryptomatte_depth = 2
sc.render.image_settings.media_type = 'MULTI_LAYER_IMAGE'
sc.render.image_settings.file_format = 'OPEN_EXR_MULTILAYER'
sc.render.image_settings.color_depth = '32'
sc.render.image_settings.exr_codec = 'ZIP'
try:
    sc.use_nodes = False
except Exception:
    pass
cam_data = bpy.data.cameras.new('IDCam')
cam = bpy.data.objects.new('IDCam', cam_data)
sc.collection.objects.link(cam)
sc.camera = cam
for s in shots:
    if only and not any(s['name'].startswith(p) for p in only):
        continue
    aw, ah = s.get('aspect', [1600, 1200])
    sc.render.resolution_x, sc.render.resolution_y = W, int(round(W * ah / aw))
    sc.render.resolution_percentage = 100
    f = Vector((s['forward_ue'][0], -s['forward_ue'][1], s['forward_ue'][2])).normalized()
    up = Vector((s['up_ue'][0], -s['up_ue'][1], s['up_ue'][2])).normalized()
    r = f.cross(up).normalized()
    up = r.cross(f).normalized()
    m = Matrix((r, up, -f)).transposed().to_4x4()
    m.translation = Vector(s['pos_b'])
    cam.matrix_world = m
    cam_data.sensor_fit = 'HORIZONTAL'
    cam_data.angle_x = math.radians(s['hfov_deg'])
    cam_data.clip_start = 0.01
    cam_data.clip_end = 1000
    sc.render.filepath = os.path.join(out_dir, s['name'] + '.exr')
    bpy.ops.render.render(write_still=True)
    print('IDSHOT', s['name'], flush=True)
