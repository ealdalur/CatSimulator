"""Animation improvements for the cat clips (runs inside Blender, on the imported GLB).

All edits keep the clip contract: same 27 names, same 31 bones, same frame ranges / durations (30 fps),
loops stay loops (last frame == first frame), locomotion stays in place.

  1. loop seams   -- looping clips get a periodic blend across the wrap (no velocity hitch at the seam)
  2. life layers  -- breathing, ear swivels, tail-tip flicks on the near-static idles (periodic per loop)
  3. Idle_Sit     -- the tail wraps visibly around the side of the body toward the front paws (cheezit2.jpg)
  4. dances       -- beat-synced grooves layered on the signature dances (head bobs, paw pumps, hip sway,
                     tail waves, scissor kicks), all with whole-number cycles per loop
  5. floor contact-- lift the body out of the floor, then plant the paws on it with analytic two-bone leg IK
                     (paws keep their world orientation, so they stay flat)
"""
import bpy
import math
import numpy as np
from mathutils import Matrix, Quaternion, Vector
from bpy_extras import anim_utils

import catlib as L

STATIC = {"Idle_Stand", "Idle_Sit", "Idle_Loaf", "Crouch_Idle", "Cuddle_Curl_Together", "Sniff_Forward", "Head_Bonk_Rub",
          "Fight_Arch_Hiss", "Swipe_Left_Paw", "Swipe_Right_Paw", "Fight_Swipe_Combo_LR", "Stretch_BackArch",
          "Dance_01_Bipedal_Groove", "Jump_Anticipation", "Jump_Land_Absorb"}
TOL = 0.0015       # allowed soft-contact sink into the floor (fur compression), m
PLANT = 0.006      # a paw whose original lowest point is below this is treated as planted, m


# ------------------------------------------------------------------------------------------------
# Clip arrays
# ------------------------------------------------------------------------------------------------
class Clip:
    def __init__(self, arm, act):
        self.arm, self.act = arm, act
        self.cb = anim_utils.action_get_channelbag_for_slot(act, act.slots[0])
        self.f0, self.f1 = [int(round(x)) for x in act.frame_range]
        self.frames = list(range(self.f0, self.f1 + 1))
        self.bones = [pb.name for pb in arm.pose.bones]
        self.bi = {n: i for i, n in enumerate(self.bones)}
        F, B = len(self.frames), len(self.bones)
        self.loc = np.zeros((F, B, 3))
        self.rot = np.zeros((F, B, 4))
        self.rot[..., 0] = 1
        self.scl = np.ones((F, B, 3))
        self.curves = {}
        for fc in self.cb.fcurves:
            bn = fc.data_path.split('"')[1]
            prop = fc.data_path.rsplit(".", 1)[1]
            arr = {"location": self.loc, "rotation_quaternion": self.rot, "scale": self.scl}.get(prop)
            if arr is None or bn not in self.bi:
                continue
            self.curves[(bn, prop, fc.array_index)] = fc
            arr[:, self.bi[bn], fc.array_index] = [fc.evaluate(f) for f in self.frames]
        self._align()

    def _align(self):
        for b in range(len(self.bones)):
            for k in range(1, len(self.frames)):
                if np.dot(self.rot[k, b], self.rot[k - 1, b]) < 0:
                    self.rot[k, b] *= -1

    @property
    def n(self):
        return len(self.frames)

    def pose(self, k):
        """Apply frame k of the arrays to the pose bones and update the depsgraph."""
        for b, name in enumerate(self.bones):
            pb = self.arm.pose.bones[name]
            pb.location = self.loc[k, b]
            pb.rotation_quaternion = self.rot[k, b]
            pb.scale = self.scl[k, b]
        bpy.context.view_layer.update()

    def read_bone(self, k, name):
        pb = self.arm.pose.bones[name]
        b = self.bi[name]
        self.loc[k, b] = pb.location[:]
        self.rot[k, b] = pb.rotation_quaternion[:]
        self.scl[k, b] = pb.scale[:]

    def write(self):
        self._align()
        arrs = {"location": self.loc, "rotation_quaternion": self.rot, "scale": self.scl}
        for (bn, prop, idx), fc in self.curves.items():
            vals = arrs[prop][:, self.bi[bn], idx]
            kp = fc.keyframe_points
            kp.clear()
            kp.add(self.n)
            co = np.empty(self.n * 2)
            co[0::2] = self.frames
            co[1::2] = vals
            kp.foreach_set("co", co)
            for p in kp:
                p.interpolation = "LINEAR"
            fc.update()


def qmul(a, b):
    w1, x1, y1, z1 = a[..., 0], a[..., 1], a[..., 2], a[..., 3]
    w2, x2, y2, z2 = b[..., 0], b[..., 1], b[..., 2], b[..., 3]
    return np.stack([w1 * w2 - x1 * x2 - y1 * y2 - z1 * z2, w1 * x2 + x1 * w2 + y1 * z2 - z1 * y2,
                     w1 * y2 - x1 * z2 + y1 * w2 + z1 * x2, w1 * z2 + x1 * y2 - y1 * x2 + z1 * w2], -1)


def qaxis(axis, ang):
    axis = np.asarray(axis, float)
    axis = axis / max(np.linalg.norm(axis), 1e-9)
    ang = np.asarray(ang, float)
    s = np.sin(ang / 2)[..., None]
    return np.concatenate([np.cos(ang / 2)[..., None], axis * s], -1)


def local_axis(arm, bone, axis_arm):
    """Bone-local axis that corresponds to an armature-space axis at rest."""
    m = arm.data.bones[bone].matrix_local.to_3x3().inverted()
    v = m @ Vector(axis_arm)
    return np.array(v.normalized())


def add_rot(clip, bone, axis_arm, ang):
    """Post-multiply a local rotation offset (radians per frame) about an armature-space rest axis."""
    if bone not in clip.bi:
        return
    b = clip.bi[bone]
    q = qaxis(local_axis(clip.arm, bone, axis_arm), np.asarray(ang))
    clip.rot[:, b] = qmul(clip.rot[:, b], q)


def phase(clip, cycles, offset=0.0):
    """Periodic phase over the clip: whole cycles per loop so the wrap stays seamless."""
    t = np.arange(clip.n) / max(clip.n - 1, 1)
    return 2 * np.pi * (cycles * t + offset)


X, Y, Z = (1, 0, 0), (0, 1, 0), (0, 0, 1)  # armature: X lateral (left = -X), Y forward, Z up


# ------------------------------------------------------------------------------------------------
# 1. loop seams
# ------------------------------------------------------------------------------------------------
def _seam_sign(arr, is_rot):
    """Per-bone sign that maps the last frame onto the first (a full 360-degree spin ends on -q)."""
    if not is_rot:
        return np.ones((1, arr.shape[1], 1))
    d = np.sum(arr[0] * arr[-1], axis=-1)
    return np.where(d < 0, -1.0, 1.0)[None, :, None]


def fix_loop(clip):
    N = clip.n - 1
    if N < 8:
        return
    for arr, is_rot in ((clip.loc, False), (clip.rot, True), (clip.scl, False)):
        x = arr.copy()
        sg = _seam_sign(x, is_rot)
        # 1) close the cycle: distribute any end mismatch over the last 30% of the clip
        drift = sg[0] * x[0] - x[N]
        ramp = L.smoothstep(0.7 * N, N, np.arange(N + 1))[:, None, None]
        x = x + drift[None] * ramp
        x[N] = sg[0] * x[0]
        # 2) smooth across the wrap: gaussian blend weighted toward the seam, using the frames on the other side
        P = 4
        ext = np.concatenate([sg * x[N - P:N], x, sg * x[1:P + 1]], 0)
        k = np.arange(-P, P + 1)
        g = np.exp(-(k / 1.4) ** 2)
        g /= g.sum()
        sm = sum(w * ext[P + d:P + d + N + 1] for d, w in zip(k, g))
        f = np.arange(N + 1)
        wgt = np.exp(-(np.minimum(f, N - f) / 3.0) ** 2)[:, None, None]
        x = x + (sm - x) * wgt
        x[N] = sg[0] * x[0]
        arr[:] = x
    clip.rot /= np.linalg.norm(clip.rot, axis=2, keepdims=True)


def vel_seam(clip):
    N = clip.n - 1
    out = 0.0
    for arr, is_rot in ((clip.loc, False), (clip.rot, True)):
        sg = _seam_sign(arr, is_rot)[0]
        out = max(out, float(np.abs(sg * (arr[N] - arr[N - 1]) - (arr[1] - arr[0])).max()))
    return out


# ------------------------------------------------------------------------------------------------
# 2. life layers for the quiet idles
# ------------------------------------------------------------------------------------------------
def life(clip, strength=1.0, tail=True):
    d = math.radians
    br = phase(clip, 1)                       # one breath per 2 s loop (resting cats: ~25-30 / min)
    add_rot(clip, "Spine_02", X, d(0.9 * strength) * np.sin(br))
    add_rot(clip, "Chest", X, d(1.1 * strength) * np.sin(br + 0.4))
    add_rot(clip, "Neck", X, -d(0.8 * strength) * np.sin(br + 0.4))  # keep the gaze steady
    # ears swivel independently (one sharper flick per loop on the left ear)
    add_rot(clip, "Ear_R", Z, d(5 * strength) * np.sin(phase(clip, 1, 0.15)))
    fl = np.exp(-((np.arange(clip.n) - clip.n * 0.62) / 1.6) ** 2)
    add_rot(clip, "Ear_L", Z, -d(14 * strength) * fl + d(3 * strength) * np.sin(phase(clip, 1, 0.55)))
    # head: slow look drift
    add_rot(clip, "Head", Z, d(2.5 * strength) * np.sin(phase(clip, 1, 0.3)))
    if tail:
        for i, bn in enumerate(L.TAIL[2:]):
            add_rot(clip, bn, Z, d((4 + 3 * i) * strength) * np.sin(phase(clip, 1, -0.12 * i)))


# ------------------------------------------------------------------------------------------------
# 3. Idle_Sit tail wrap
# ------------------------------------------------------------------------------------------------
SIT_TAIL = {
    # control points (x, y, z) in armature space, rest units (m); +x is the cat's right side
    "wrap": [(0.045, -0.100, 0.024), (0.082, -0.062, 0.024), (0.094, -0.008, 0.022), (0.084, 0.048, 0.022),
             (0.055, 0.098, 0.022), (0.020, 0.130, 0.024)],
    "behind": [(0.030, -0.140, 0.024), (0.070, -0.172, 0.024), (0.120, -0.180, 0.026), (0.165, -0.160, 0.030),
               (0.195, -0.125, 0.040), (0.205, -0.090, 0.055)],
}


def polyline_points(start, ctrl, lengths):
    pts = [np.array(start)] + [np.array(c) for c in ctrl]
    seg = [np.linalg.norm(pts[i + 1] - pts[i]) for i in range(len(pts) - 1)]
    cum = np.concatenate([[0], np.cumsum(seg)])
    out, s = [], 0.0
    for ln in lengths:
        s += ln
        s_c = min(s, cum[-1] - 1e-6)
        i = int(np.searchsorted(cum, s_c, side="right") - 1)
        t = (s_c - cum[i]) / max(seg[i], 1e-9)
        p = pts[i] + (pts[i + 1] - pts[i]) * t
        if s > cum[-1]:  # path shorter than the tail: continue straight
            dirv = (pts[-1] - pts[-2]) / max(seg[-1], 1e-9)
            p = pts[-1] + dirv * (s - cum[-1])
        out.append(p)
    return out


def aim_bone(arm, name, target):
    pb = arm.pose.bones[name]
    M = pb.matrix.copy()
    head = M.to_translation()
    cur = (pb.tail - pb.head).normalized()
    want = (Vector(target) - head).normalized()
    R = cur.rotation_difference(want).to_matrix().to_4x4()
    M3 = R @ M
    M3.translation = head
    pb.matrix = M3
    bpy.context.view_layer.update()


def sit_tail(clip, mode, flick=0.012):
    lengths = [clip.arm.data.bones[b].length for b in L.TAIL]
    n = clip.n
    for k in range(n):
        clip.pose(k)
        start = clip.arm.pose.bones["Tail_01"].head
        ctrl = [list(c) for c in SIT_TAIL[mode]]
        # living tip: the last control points twitch sideways once per loop
        w = math.sin(2 * math.pi * k / (n - 1))
        ctrl[-1][0] += flick * w
        ctrl[-2][0] += flick * 0.4 * w
        if mode == "wrap":
            ctrl[-1][2] += 0.006 * max(0.0, math.sin(2 * math.pi * k / (n - 1) + 0.5))  # tip lifts a little
        pts = polyline_points(start, ctrl, lengths)
        for bn, p in zip(L.TAIL, pts):
            aim_bone(clip.arm, bn, p)
            clip.read_bone(k, bn)


# ------------------------------------------------------------------------------------------------
# 4. dances
# ------------------------------------------------------------------------------------------------
def groove(clip, which):
    d = math.radians
    beat4 = phase(clip, 4)        # 4 beats per 1.6 s loop
    beat2 = phase(clip, 2)
    bar = phase(clip, 1)
    if which == "Dance_01_Bipedal_Groove":
        # "raise the roof": alternating paw pumps, head bob on every beat, shoulder roll, tail swish
        add_rot(clip, "UpperArm_L", X, d(16) * np.maximum(0, np.sin(beat2)) ** 2)
        add_rot(clip, "UpperArm_R", X, d(16) * np.maximum(0, -np.sin(beat2)) ** 2)
        add_rot(clip, "Forearm_L", X, -d(14) * np.maximum(0, np.sin(beat2)) ** 2)
        add_rot(clip, "Forearm_R", X, -d(14) * np.maximum(0, -np.sin(beat2)) ** 2)
        add_rot(clip, "Head", X, d(7) * np.sin(beat4 / 2) ** 2 - d(3.5))
        add_rot(clip, "Chest", Y, d(6) * np.sin(beat2))
        add_rot(clip, "Spine_02", Y, -d(3) * np.sin(beat2))
        for i, bn in enumerate(L.TAIL[1:]):
            add_rot(clip, bn, Z, d(8 + 2 * i) * np.sin(bar * 2 - 0.5 * i))
        add_rot(clip, "Ear_L", Z, -d(8) * np.maximum(0, np.sin(beat4)) ** 2)
        add_rot(clip, "Ear_R", Z, d(8) * np.maximum(0, np.sin(beat4 + np.pi)) ** 2)
    elif which == "Dance_02_Catwalk_Shuffle":
        # runway strut: hip sway, counter-swaying shoulders, head bob, an S-wave travelling down the tail
        add_rot(clip, "Pelvis", Y, d(6) * np.sin(beat2))
        add_rot(clip, "Chest", Y, -d(5) * np.sin(beat2))
        add_rot(clip, "Head", X, d(5) * np.sin(beat4))
        add_rot(clip, "Head", Y, d(4) * np.sin(beat2))
        for i, bn in enumerate(L.TAIL):
            add_rot(clip, bn, Z, d(7 + 2 * i) * np.sin(beat2 - 0.7 * i))
        add_rot(clip, "Ear_L", Z, -d(6) * np.sin(beat4))
        add_rot(clip, "Ear_R", Z, d(6) * np.sin(beat4))
    elif which == "Dance_03_Headspin_Breakdance":
        # windmill legs: alternating scissor kicks while spinning, tail whips in a circle
        add_rot(clip, "Thigh_L", X, d(24) * np.sin(beat2))
        add_rot(clip, "Thigh_R", X, -d(24) * np.sin(beat2))
        add_rot(clip, "Shin_L", X, -d(14) * np.maximum(0, np.sin(beat2)) ** 2)
        add_rot(clip, "Shin_R", X, -d(14) * np.maximum(0, -np.sin(beat2)) ** 2)
        add_rot(clip, "Thigh_L", Z, -d(10) * np.sin(beat2) ** 2)
        add_rot(clip, "Thigh_R", Z, d(10) * np.sin(beat2) ** 2)
        for i, bn in enumerate(L.TAIL[1:]):
            add_rot(clip, bn, Z, d(10 + 3 * i) * np.sin(beat2 - 0.6 * i))
            add_rot(clip, bn, X, d(6 + 2 * i) * np.cos(beat2 - 0.6 * i))
    clip.rot /= np.linalg.norm(clip.rot, axis=2, keepdims=True)


# ------------------------------------------------------------------------------------------------
# 5. floor contact with analytic leg IK
# ------------------------------------------------------------------------------------------------
class MeshProbe:
    def __init__(self, mesh, W, names):
        self.mesh = mesh
        dom = np.array([names[i] for i in W.argmax(1)])
        # the hind "foot" is hock + toes: seated and crouching cats rest on their hocks
        feet = {"Paw_L": ["Paw_L"], "Paw_R": ["Paw_R"], "HindPaw_L": ["Hock_L", "HindPaw_L"], "HindPaw_R": ["Hock_R", "HindPaw_R"]}
        self.paw = {p: np.isin(dom, feet[p]) for p in L.PAWS}
        self.nonpaw = ~np.isin(dom, sum(feet.values(), []))
        # whiskers and eyes never touch the floor in a meaningful way; ignore whiskers (they bend)
        self.nonpaw &= ~L.material_vertex_mask(mesh, 2)

    def co(self):
        dg = bpy.context.evaluated_depsgraph_get()
        ev = self.mesh.evaluated_get(dg)
        m = ev.to_mesh()
        c = np.empty(len(m.vertices) * 3, np.float32)
        m.vertices.foreach_get("co", c)
        ev.to_mesh_clear()
        return c.reshape(-1, 3)


def set_world_rot_keep(arm, name, M_world_rot, head):
    pb = arm.pose.bones[name]
    M = M_world_rot.to_4x4()
    M.translation = head
    pb.matrix = M
    bpy.context.view_layer.update()


def two_bone(arm, upper, lower, end_target):
    """Move the end of `lower` to end_target, keeping both bone lengths and the original bend plane."""
    pu, pl = arm.pose.bones[upper], arm.pose.bones[lower]
    A, B, C = np.array(pu.head), np.array(pl.head), np.array(pl.tail)
    T = np.array(end_target)
    l1, l2 = np.linalg.norm(B - A), np.linalg.norm(C - B)
    dv = T - A
    dlen = float(np.clip(np.linalg.norm(dv), abs(l1 - l2) + 1e-5, (l1 + l2) * 0.9995))
    u = dv / max(np.linalg.norm(dv), 1e-9)
    # bend direction: the original elbow / knee offset from the A-C line
    off = (B - A) - np.dot(B - A, u) * u
    if np.linalg.norm(off) < 1e-6:
        off = np.cross(np.cross(C - A, B - A), u)
    v = off / max(np.linalg.norm(off), 1e-9)
    cosA = (l1 ** 2 + dlen ** 2 - l2 ** 2) / (2 * l1 * dlen)
    a = math.acos(float(np.clip(cosA, -1, 1)))
    B2 = A + l1 * (math.cos(a) * u + math.sin(a) * v)
    C2 = A + u * dlen
    aim_bone(arm, upper, B2)
    aim_bone(arm, lower, C2)


LIMBS = {  # paw -> (upper, lower, kept-orientation chain below)
    "Paw_L": ("UpperArm_L", "Forearm_L", ["Paw_L"]),
    "Paw_R": ("UpperArm_R", "Forearm_R", ["Paw_R"]),
    "HindPaw_L": ("Thigh_L", "Shin_L", ["Hock_L", "HindPaw_L"]),
    "HindPaw_R": ("Thigh_R", "Shin_R", ["Hock_R", "HindPaw_R"]),
}


def ground(clip, probe, loop, snap_float):
    arm = clip.arm
    n = clip.n
    lift = np.zeros(n)
    pawz = np.zeros((n, 4))
    for k in range(n):
        clip.pose(k)
        c = probe.co()
        lift[k] = max(0.0, -float(c[probe.nonpaw, 2].min()) - TOL)
        for j, p in enumerate(L.PAWS):
            pawz[k, j] = float(c[probe.paw[p], 2].min())
    # temporal smoothing of the lift (circular for loops), never below the raw need
    if lift.max() > 0:
        src = lift[:-1] if loop else lift
        pad = np.concatenate([src[-3:], src, src[:3]]) if loop else np.concatenate([[src[0]] * 3, src, [src[-1]] * 3])
        mx = np.max(np.stack([pad[i:i + len(src)] for i in range(2, 5)]), 0)
        padm = np.concatenate([mx[-2:], mx, mx[:2]]) if loop else np.concatenate([[mx[0]] * 2, mx, [mx[-1]] * 2])
        sm = np.mean(np.stack([padm[i:i + len(src)] for i in range(5)]), 0)
        sm = np.maximum(sm, src)
        lift = np.concatenate([sm, sm[:1]]) if loop else sm
    stats = {"lift_max_cm": round(float(lift.max() * 100), 2), "paw_moves": 0}
    pel = "Pelvis"
    for k in range(n):
        floating = snap_float and ((pawz[k] < PLANT) & (pawz[k] > TOL)).any()
        if lift[k] <= 1e-5 and (pawz[k] >= -TOL).all() and not floating:
            continue
        clip.pose(k)
        # remember the paw chains' world placement before the lift
        keep = {}
        for p, (up, lo, chain) in LIMBS.items():
            keep[p] = [(arm.pose.bones[b].matrix.to_3x3().copy(), Vector(arm.pose.bones[b].head)) for b in chain]
        if lift[k] > 0:
            pb = arm.pose.bones[pel]
            M = pb.matrix.copy()
            M.translation = M.translation + Vector((0, 0, lift[k]))
            pb.matrix = M
            bpy.context.view_layer.update()
            clip.read_bone(k, pel)
        for j, (p, (up, lo, chain)) in enumerate(LIMBS.items()):
            z0 = pawz[k, list(L.PAWS).index(p)]
            if z0 < PLANT and (snap_float or z0 < 0):
                dz = -z0            # planted (or sunk) -> sole exactly on the floor
            else:
                dz = max(0.0, -z0)  # swinging -> keep its original world height
            if lift[k] <= 1e-5 and abs(dz) < 1e-4:
                continue
            first_rot, first_head = keep[p][0]
            target = first_head + Vector((0, 0, dz))
            two_bone(arm, up, lo, target)
            for (rot, head), b in zip(keep[p], chain):
                set_world_rot_keep(arm, b, rot, Vector(arm.pose.bones[b].head))
            for b in [up, lo] + chain:
                clip.read_bone(k, b)
            stats["paw_moves"] += 1
    return stats


# ------------------------------------------------------------------------------------------------
def stage_animation(cat, arm, mesh):
    W, names = L.vertex_weights(mesh)
    probe = MeshProbe(mesh, W, names)
    arm.animation_data_create()
    saved = arm.animation_data.action
    arm.animation_data.action = None
    report = {}
    for act in list(bpy.data.actions):
        nm = act.name
        clip = Clip(arm, act)
        loop = nm in L.LOOP_CLIPS
        r = {}
        if nm == "Idle_Sit":
            life(clip, 1.0, tail=False)
            sit_tail(clip, "behind" if cat == "oreo" else "wrap")
            r["tail"] = "behind" if cat == "oreo" else "wrap"
        elif nm in ("Idle_Loaf", "Cuddle_Curl_Together"):
            life(clip, 0.8, tail=True)
        elif nm == "Idle_Stand":
            life(clip, 0.6, tail=False)   # already has a tail sway and ear twitches
        elif nm.startswith("Dance_"):
            groove(clip, nm)
        if loop:
            r["loop_vel_seam_before"] = round(vel_seam(clip), 4)
            fix_loop(clip)
            r["loop_vel_seam_after"] = round(vel_seam(clip), 4)
        r.update(ground(clip, probe, loop, nm in STATIC))
        clip.write()
        report[nm] = r
        print("ANIM", cat, nm, r)
    arm.animation_data.action = saved
    return report
