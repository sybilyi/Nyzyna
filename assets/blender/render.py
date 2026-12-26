"""Blender entry point. Usage: blender -b --factory-startup -noaudio -P render.py -- <job> [--draft]

Jobs: device ids and sprite ids of layout.json. Results go to build/ui/raw as linear, premultiplied half-float
arrays; finish.py turns them into WebP.
"""
import math
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bpy
import numpy as np
from mathutils import Vector

import nyzlib as nz

ARGS = sys.argv[sys.argv.index("--") + 1:]
DRAFT = "--draft" in ARGS
LAYOUT = nz.load_layout()
PPU = LAYOUT["pixelsPerUnit"]


def samples(n):
    return max(n // 6, 32) if DRAFT else n


def device_frame(dev):
    w, h = dev["size"]
    l, t, r, b = dev["margin"]
    nz.frame(-l, -t, w + l + r, h + t + b, PPU)


def bare_pass(did):
    """The same picture without controls, from which finish.py lights the areas under them."""
    s = bpy.context.scene
    ctl = [o for o in s.objects if o.get("control")]
    for o in ctl:
        o.hide_render = True
    n, s.cycles.samples = s.cycles.samples, max(s.cycles.samples // 3, 32)
    nz.save_raw(did + "_bare", nz.render_array(did + "_bare"))
    s.cycles.samples = n
    for o in ctl:
        o.hide_render = False


def ground_shadow_pass(did):
    """Shadow of a standing device on the horizontal floor: tight and dark under the feet, soft towards the viewer.

    The key light would throw it back behind the device, where a dark stage shows nothing. A wide top light a little
    behind and to the left lets it fall forward, as in a product photo."""
    s = bpy.context.scene
    y = s["floor_y"]
    for o in list(s.objects):
        if o.type in ("MESH", "CURVE"):
            o.visible_camera = False
        elif o.type == "LIGHT":
            bpy.data.objects.remove(o)
    bpy.data.objects.remove(bpy.data.objects["stage"])
    white = nz.mat_plain("white", (0.8, 0.8, 0.8, 1), 1.0, Specular_IOR_Level=0.0)
    st = nz.floor_plane(y, white, -4000.0, 4000.0)
    sky = bpy.data.worlds.new("sky")
    sky.use_nodes = True
    sky.node_tree.nodes["Background"].inputs[0].default_value = (1, 1, 1, 1)
    sky.node_tree.nodes["Background"].inputs[1].default_value = 0.55
    s.world = sky
    L = bpy.data.objects.new("Top", bpy.data.lights.new("Top", "SUN"))
    L.data.energy, L.data.angle = 2.6, math.radians(50)
    L.rotation_euler = Vector((-0.22, 0.92, -0.32)).to_track_quat("Z", "Y").to_euler()
    s.collection.objects.link(L)
    s.render.resolution_percentage = 34
    a = nz.render_array(did + "_sh")
    for o in list(s.objects):
        if o.type in ("MESH", "CURVE") and o is not st:
            o.hide_render = True
    s.cycles.samples = 64
    ref = nz.render_array(did + "_shref")
    s.render.resolution_percentage = 100
    lum = lambda x: x[..., :3].mean(-1)
    sh = np.clip(1 - lum(a) / np.median(lum(ref)), 0, 1)
    # nothing beside or above the device: the floor behind its front feet fades out
    dev = LAYOUT["devices"][did]
    rows = (np.arange(sh.shape[0]) + 0.5) / sh.shape[0] * (dev["size"][1] + dev["margin"][1] + dev["margin"][3]) - dev["margin"][1]
    q = np.clip((rows - (dev["size"][1] - 26)) / 20.0, 0, 1)
    nz.save_raw(did + "_shadow", np.dstack([sh * (q * q * (3 - 2 * q))[:, None]] * 4))


def shadow_pass(did, dev, depth):
    """Darkness that the device throws on the stage: 1 - light with device / light without it."""
    for o in list(bpy.context.scene.objects):
        if o.type == "MESH" or o.type == "CURVE":
            o.visible_camera = False
    white = nz.mat_plain("white", (0.8, 0.8, 0.8, 1), 1.0, Specular_IOR_Level=0.0)
    st = bpy.data.objects["stage"]
    st.data.materials[0] = white
    st.visible_camera = True
    s = bpy.context.scene
    l, t, r, b = dev["margin"]
    s.render.resolution_percentage = 34
    a = nz.render_array(did + "_sh")
    for o in list(s.objects):
        if o.type in ("MESH", "CURVE") and o is not st:
            o.hide_render = True
    s.cycles.samples = 64
    ref = nz.render_array(did + "_shref")
    s.render.resolution_percentage = 100
    lum = lambda x: x[..., :3].mean(-1)
    sh = np.clip(1 - lum(a) / np.median(lum(ref)), 0, 1)
    nz.save_raw(did + "_shadow", np.dstack([sh] * 4))


def paint_for(hexcol, light_ink, haze=0.040):
    """Pigment that comes out as the wanted colour under this light: reflections add haze, so the paint is richer.
    The constants were fitted on the nine finished pedals. Under light lettering the paint is a little darker, so that
    every label keeps a contrast of about 4.5."""
    gain = 1.18 if light_ink else 1.06
    return tuple(max((c - haze) / gain, c * 0.55) for c in nz.lin(hexcol)[:3]) + (1.0,)


def job_pedal(did, dev):
    nz.reset(samples(1536))
    nz.studio()
    w, h = dev["size"]
    ink = nz.lin(dev["ink"])
    light_ink = sum(ink[:3]) > 1.0
    base = paint_for(dev["enamel"], light_ink)
    line = nz.mix(base, ink, 0.36 if light_ink else 0.60)
    m = nz.mat_enamel(base, ink, line, os.path.join(nz.PRINTS, did + ".png"), (0, 0, w, h),
                      sheen=0.020 if light_ink else 0.020)
    nz.pedal_box(w, h, m)
    for c in dev["controls"]:
        if c["type"] == "fader":
            nz.fader_slot(c["x"], c["y"], c["travel"])
    for side, x in ((-1, nz.DRAFT * 0.6), (1, w - nz.DRAFT * 0.6)):
        nz.jack(side, x, 98 if h < 340 else 130, -nz.PEDAL_DEPTH * 0.5)
    nz.place_controls(dev)
    st = nz.stage_plane(-nz.PEDAL_DEPTH - 1, nz.mat_plain("stage", nz.lin("#1D2220"), 0.6))
    st.visible_camera = False
    device_frame(dev)
    nz.save_raw(did, nz.render_array(did))
    bare_pass(did)
    shadow_pass(did, dev, nz.PEDAL_DEPTH)


def job_amp300(did, dev):
    nz.reset(samples(1536))
    nz.studio()
    pz = nz.amp300(dev, nz.PRINTS)
    nz.place_controls(dev, pz)
    st = nz.floor_plane(bpy.context.scene["floor_y"], nz.mat_plain("stage", nz.lin("#1D2220"), 0.6))
    st.visible_camera = False
    device_frame(dev)
    nz.save_raw(did, nz.render_array(did))
    bare_pass(did)
    ground_shadow_pass(did)
    # glow layer: the same model in a dark room, only the heaters shine
    nz.reset(samples(4096))
    pz = nz.amp300(dev, nz.PRINTS, lit=True)
    nz.place_controls(dev, pz)
    bpy.context.scene.render.film_transparent = False
    bpy.context.scene.cycles.sample_clamp_indirect = 3.0
    device_frame(dev)
    nz.save_raw(did + "_glow", nz.render_array(did + "_glow"))


def job_plain(did, dev):
    """Drive, Split panel, Capture and cabinets: one body picture and its shadow."""
    nz.reset(samples(1536))
    nz.studio()
    z, depth = 0.0, dev.get("depth", 0)
    if dev["kind"] == "drive":
        nz.drive_body(dev, nz.PRINTS)
        depth = nz.DRIVE_DEPTH
    elif dev["kind"] == "rack":
        nz.split_panel(dev, nz.PRINTS)
    elif dev["kind"] == "capture":
        z = nz.capture_head(dev, nz.PRINTS)
    else:
        nz.cabinet(dev, nz.PRINTS)
    nz.place_controls(dev, z)
    standing = nz.VIEW == "standing"
    ground = nz.mat_plain("stage", nz.lin("#1D2220"), 0.6)
    st = nz.floor_plane(bpy.context.scene["floor_y"], ground) if standing else nz.stage_plane(-depth - 1, ground)
    st.visible_camera = False
    device_frame(dev)
    nz.save_raw(did, nz.render_array(did))
    if dev["controls"]:
        bare_pass(did)
    if standing:
        ground_shadow_pass(did)
    else:
        shadow_pass(did, dev, depth)


def job_floating(sid, sp, build, gap, strength):
    """Sprite with its own soft shadow in the alpha channel: fader caps and microphones move over the picture."""
    nz.reset(samples(2048))
    nz.studio()
    build()
    objs = [o for o in bpy.context.scene.objects if o.type == "MESH"]
    st = nz.stage_plane(-gap, nz.mat_plain("white", (0.18, 0.18, 0.18, 1), 1.0, Specular_IOR_Level=0.0))
    st.visible_camera = False
    sprite_frame(sp)
    body = nz.render_array(sid)
    st.visible_camera = True
    for o in objs:
        o.visible_camera = False
    lum = lambda a: a[..., :3].mean(-1)
    sh = lum(nz.render_array(sid))
    for o in objs:
        o.hide_render = True
    s = np.clip(1 - sh / np.median(lum(nz.render_array(sid))), 0, 1) * strength
    h, w = s.shape
    y, x = np.mgrid[0:h, 0:w]
    e = np.clip((np.minimum(np.minimum(x, w - 1 - x), np.minimum(y, h - 1 - y)) - 2) / (0.13 * min(w, h)), 0, 1)
    s = s * e * e * (3 - 2 * e)
    body[..., 3] += s * (1 - body[..., 3])
    nz.save_raw(sid, body[None])


def sprite_frame(sp, border=0):
    w, h = sp["frame"]
    ax, ay = sp["anchor"]
    nz.frame(-ax / PPU, -ay / PPU, w / PPU, h / PPU, PPU)


def bounce_plate(colour="#5B5A54"):
    p = nz.stage_plane(-0.05, nz.mat_plain("plate", nz.lin(colour), 0.45))
    p.visible_camera = False
    return p


def job_knob(sid, sp):
    nz.reset(samples(640))
    nz.studio()
    bounce_plate()
    g = nz.BUILDERS[sid](sp)
    sprite_frame(sp)
    n = sp["frames"]
    todo = range(n) if not DRAFT else range(0, n, 10)
    w, h = sp["frame"]
    out = np.zeros((n, h, w, 4), np.float16)
    for i in todo:
        g.rotation_euler = (0, 0, -math.radians(-135 + 270 * i / (n - 1)))
        out[i] = nz.render_array(sid)
    if DRAFT:                                              # drafts show the nearest rendered angle
        for i in range(n):
            out[i] = out[min(int(round(i / 10.0)) * 10, n - 1)]
    nz.save_raw(sid, out)


def job_frames(sid, sp, builders):
    out = []
    for b in builders:
        nz.reset(samples(2048))
        nz.studio()
        bounce_plate()
        b()
        sprite_frame(sp)
        out.append(nz.render_array(sid))
    nz.save_raw(sid, np.stack(out))


JOBS = {
    "foot": lambda s, sp: job_frames(s, sp, [lambda: nz.footswitch(sp["size"], False), lambda: nz.footswitch(sp["size"], True)]),
    "bat": lambda s, sp: job_frames(s, sp, [lambda k=k: nz.bat_toggle(sp["size"], k) for k in range(3)]),
    "bat_s": lambda s, sp: job_frames(s, sp, [lambda k=k: nz.bat_toggle(sp["size"], k) for k in range(3)]),
    "jewel": lambda s, sp: job_frames(s, sp, [lambda: nz.jewel(sp["size"], False), lambda: nz.jewel(sp["size"], True)]),
    "lamp_small": lambda s, sp: job_frames(s, sp, [lambda: nz.lamp(sp["size"], False), lambda: nz.lamp(sp["size"], True)]),
    "fader_cap": lambda s, sp: job_floating(s, sp, lambda: nz.fader_cap(sp["size"]), 0.0, 0.85),
    "fader_cap_l": lambda s, sp: job_floating(s, sp, lambda: nz.fader_cap(sp["size"], 0.66), 0.0, 0.85),
    "lamp": lambda s, sp: job_frames(s, sp, [lambda: nz.lamp(sp["size"], False), lambda: nz.lamp(sp["size"], True)]),
}


def main():
    for job in [a for a in ARGS if not a.startswith("--")]:
        t = time.time()
        nz.set_view((LAYOUT["devices"].get(job) or LAYOUT["sprites"][job]).get("view", "floor"))
        if job in LAYOUT["devices"]:
            dev = LAYOUT["devices"][job]
            {"pedal": job_pedal, "amp300": job_amp300}.get(dev["kind"], job_plain)(job, dev)
        elif job.startswith("knob"):
            job_knob(job, LAYOUT["sprites"][job])
        elif job.startswith("mic_"):
            job_floating(job, LAYOUT["sprites"][job], lambda: nz.microphone(job[4:]), 46.0, 0.75)
        else:
            JOBS[job](job, LAYOUT["sprites"][job])
        mark = os.path.join(nz.RAW, job + ".draft")        # render_all.py refuses to call the artwork finished while one exists
        if DRAFT:
            open(mark, "w").close()
        elif os.path.exists(mark):
            os.remove(mark)
        print("JOB %s %.1f s" % (job, time.time() - t), flush=True)


main()
