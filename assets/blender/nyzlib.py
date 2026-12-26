"""Nyzyna hardware library: scene, light, materials, part builders and contour-line fields.

Imported by two interpreters:
  * Blender's Python (bpy available): everything that builds and renders models;
  * the system Python (no bpy): layout access, colour helpers, contour fields, slot geometry.

Coordinates
-----------
One Blender unit is one design unit. The front face of every device lies in the plane z = 0, x to the
right, +Y up the picture, +Z towards the viewer. The camera is orthographic, a world point (X, Y, Z) appears at
picture height  up = Y*cos(t) + Z*sin(t).  at(x, y, z) is the inverse: the world point of height z that appears
at layout position (x, y).

Two views, chosen per device and sprite with "view" in layout.json:
  floor      t = +16: the device lies on the floor and leans towards the player (pedals, Drive). Its lower wall shows.
  standing   t = -10: the device stands, the camera is a little above it (amplifier, rack, cabinets, microphones).
             Its top shows, gravity is -Y, the floor is a plane y = const under the feet.
  front      t = 0: flat controls of the program itself (large fader cap).
Every job calls set_view() first; nothing may keep CT or ST from before that call.
"""
import json
import math
import os

import numpy as np

try:
    import bpy
    from mathutils import Matrix, Vector
except ImportError:
    bpy = None

VIEWS = {"floor": 16.0, "standing": -10.0, "front": 0.0}
VIEW, TILT, CT, ST = "floor", 0.0, 1.0, 0.0


def set_view(name):
    global VIEW, TILT, CT, ST
    VIEW, TILT = name, math.radians(VIEWS[name])
    CT, ST = math.cos(TILT), math.sin(TILT)


set_view("floor")

HERE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.dirname(HERE)
ROOT = os.path.dirname(ASSETS)
BUILD = os.path.join(ROOT, "build", "ui")          # intermediate files, never shipped
PRINTS = os.path.join(BUILD, "prints")
RAW = os.path.join(BUILD, "raw")

# Work in progress never touches the shipped files: with NYZ_STAGE set to a folder, layout.json is read from there and
# the pictures go to its img folder. ship.py moves them into assets when they are right.
STAGE = os.environ.get("NYZ_STAGE")

CREAM = "#F1EADB"


def load_layout():
    p = os.path.join(STAGE or ASSETS, "layout.json")
    with open(p if os.path.exists(p) else os.path.join(ASSETS, "layout.json"), encoding="utf-8") as f:
        return json.load(f)


def find_image(path):
    """A picture of layout.json: the staged one if there is one, else the shipped one."""
    p = os.path.join(STAGE or ASSETS, path)
    return p if os.path.exists(p) else os.path.join(ASSETS, path)


def at(x, y, z=0.0):
    return (x, (-y - z * ST) / CT, z)


def lin(hexcol, a=1.0):
    """'#RRGGBB' (sRGB) to a linear RGBA tuple."""
    c = [int(hexcol[i:i + 2], 16) / 255.0 for i in (1, 3, 5)]
    return tuple(v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4 for v in c) + (a,)


def mix(a, b, t):
    return tuple(x + (y - x) * t for x, y in zip(a, b))


# ----------------------------------------------------------------------------------------------------
# Contour fields and line extraction (numpy only)
# ----------------------------------------------------------------------------------------------------

def smooth_noise(shape, cell, seed, octaves=1, gain=0.5):
    """Band-limited noise in -1..1; cell = feature size in samples."""
    h, w = shape
    out = np.zeros(shape, np.float32)
    amp, total = 1.0, 0.0
    rng = np.random.default_rng(seed)
    for _ in range(octaves):
        gh, gw = int(h / cell) + 5, int(w / cell) + 5
        g = rng.uniform(-1, 1, (gh, gw)).astype(np.float32)
        ys, xs = np.arange(h) / cell + 1.0, np.arange(w) / cell + 1.0
        yi, xi = ys.astype(int), xs.astype(int)
        fy, fx = (ys - yi)[:, None], (xs - xi)[None, :]

        def wts(f):                                     # uniform cubic B-spline: smooth second derivative
            return ((1 - f) ** 3 / 6, (3 * f ** 3 - 6 * f ** 2 + 4) / 6,
                    (-3 * f ** 3 + 3 * f ** 2 + 3 * f + 1) / 6, f ** 3 / 6)
        wy, wx = wts(fy), wts(fx)
        acc = np.zeros(shape, np.float32)
        for j in range(4):
            row = np.zeros(shape, np.float32)
            for i in range(4):
                row += wx[i] * g[np.ix_(yi + j - 1, xi + i - 1)]
            acc += wy[j] * row
        out += amp * acc * 1.6
        total += amp
        amp *= gain
        cell = max(cell / 2.0, 2.0)
    return out / total


def line_mask(field, ppu, width, step=1.0, offset=0.0, soft=0.5):
    """Anti-aliased contour lines of constant width (units) at field = offset + k * step."""
    gy, gx = np.gradient(field)
    grad = np.hypot(gx, gy) + 1e-6
    f = (field - offset) / step
    d = np.abs(f - np.round(f)) * step / grad           # distance to the nearest line in pixels
    m = np.clip((width * ppu * 0.5 - d) + soft, 0, 1)
    flat = grad < step / (width * ppu * 90)              # plateaus would otherwise fill in
    m[flat] = 0
    return m


def rounded_box_sdf(X, Y, cx, cy, hw, hh, r):
    qx, qy = np.abs(X - cx) - (hw - r), np.abs(Y - cy) - (hh - r)
    return np.hypot(np.maximum(qx, 0), np.maximum(qy, 0)) + np.minimum(np.maximum(qx, qy), 0) - r


def resample_closed(poly, step):
    p = np.vstack([poly, poly[:1]])
    s = np.concatenate([[0], np.cumsum(np.hypot(*np.diff(p, axis=0).T))])
    n = max(int(s[-1] / step), 8)
    t = np.linspace(0, s[-1], n, endpoint=False)
    return np.column_stack([np.interp(t, s, p[:, 0]), np.interp(t, s, p[:, 1])]), s[-1]


def stroke_outline(line, width, cap=6):
    """Closed polygon of a polyline stroked with round ends."""
    t = np.gradient(line, axis=0)
    t /= np.maximum(np.hypot(t[:, 0], t[:, 1]), 1e-9)[:, None]
    nrm = np.column_stack([-t[:, 1], t[:, 0]]) * (width / 2)
    a0, a1 = math.atan2(t[-1, 1], t[-1, 0]), math.atan2(t[0, 1], t[0, 0])
    end = [line[-1] + width / 2 * np.array([math.cos(a0 + p), math.sin(a0 + p)])
           for p in np.linspace(math.pi / 2, -math.pi / 2, cap + 2)[1:-1]]
    beg = [line[0] + width / 2 * np.array([math.cos(a1 + p), math.sin(a1 + p)])
           for p in np.linspace(-math.pi / 2, -math.pi * 1.5, cap + 2)[1:-1]]
    return np.vstack([line + nrm, end, (line - nrm)[::-1], beg])


# ----------------------------------------------------------------------------------------------------
# Everything below needs Blender
# ----------------------------------------------------------------------------------------------------

def reset(samples=512, denoise=True):
    """Empty file, Cycles on OptiX, linear output with transparent film."""
    bpy.ops.wm.read_factory_settings(use_empty=True)
    prefs = bpy.context.preferences.addons["cycles"].preferences
    prefs.compute_device_type = "OPTIX"
    prefs.get_devices()
    for d in prefs.devices:
        d.use = d.type == "OPTIX"
    s = bpy.context.scene
    s.render.engine = "CYCLES"
    s.view_settings.view_transform = "Standard"
    s.view_settings.look = "None"
    c = s.cycles
    c.device = "GPU"
    c.samples = samples
    c.use_adaptive_sampling = True
    c.adaptive_threshold = 0.004
    c.use_denoising = denoise
    c.denoiser = "OPENIMAGEDENOISE"
    c.denoising_input_passes = "RGB_ALBEDO_NORMAL"
    c.denoising_prefilter = "ACCURATE"
    c.denoising_use_gpu = True
    c.max_bounces = 10
    c.diffuse_bounces = 4
    c.glossy_bounces = 6
    c.transmission_bounces = 10
    c.transparent_max_bounces = 24
    c.sample_clamp_indirect = 8.0
    c.filter_width = 1.1
    c.seed = 7
    c.use_animated_seed = False
    s.render.film_transparent = True
    s.render.use_persistent_data = False                 # 5.2.3 renders some materials black with it
    s.render.image_settings.media_type = "IMAGE"
    s.render.image_settings.file_format = "OPEN_EXR"
    s.render.image_settings.color_mode = "RGBA"
    s.render.image_settings.color_depth = "32"
    s.render.resolution_percentage = 100
    cam = bpy.data.objects.new("Camera", bpy.data.cameras.new("Camera"))
    cam.data.type = "ORTHO"
    cam.data.sensor_fit = "HORIZONTAL"
    cam.data.clip_start, cam.data.clip_end = 1.0, 9000.0
    cam.rotation_euler = (TILT, 0, 0)
    s.collection.objects.link(cam)
    s.camera = cam
    return s


def frame(x0, y0, w, h, ppu=3):
    """Look at the layout rectangle x0, y0, w, h."""
    s = bpy.context.scene
    s.render.resolution_x, s.render.resolution_y = int(round(w * ppu)), int(round(h * ppu))
    s.camera.data.ortho_scale = w
    c = Vector(at(x0 + w / 2, y0 + h / 2))
    s.camera.location = c + Vector((0, -ST, CT)) * 3000.0


def render_array(tag):
    """Render and return float32 [h, w, 4], linear, premultiplied, first row on top."""
    s = bpy.context.scene
    os.makedirs(RAW, exist_ok=True)
    path = os.path.join(RAW, "_%s_%d.exr" % (tag, os.getpid()))
    s.render.filepath = path
    bpy.ops.render.render(write_still=True)
    img = bpy.data.images.load(path, check_existing=False)
    w, h = img.size
    buf = np.empty(w * h * 4, np.float32)
    img.pixels.foreach_get(buf)
    bpy.data.images.remove(img)
    os.remove(path)
    return buf.reshape(h, w, 4)[::-1]


def save_raw(name, arr):
    os.makedirs(RAW, exist_ok=True)
    np.save(os.path.join(RAW, name + ".npy"), np.clip(arr, 0, 6e4).astype(np.float16))


# ---- light -----------------------------------------------------------------------------------------

def _softbox(D, centre, half_w, half_h, soft, value, tint, falloff=0.35, roll=0.0):
    c = np.array(centre, np.float64)
    c /= np.linalg.norm(c)
    up = np.array([0, 1.0, 0]) if abs(c[1]) < 0.9 else np.array([0, 0, 1.0])
    r = np.cross(up, c)
    r /= np.linalg.norm(r)
    u = np.cross(c, r)
    r, u = r * math.cos(roll) + u * math.sin(roll), u * math.cos(roll) - r * math.sin(roll)
    front = D @ c
    a = np.degrees(np.arctan2(D @ r, front))
    b = np.degrees(np.arctan2(D @ u, front))
    q = np.hypot(np.maximum(np.abs(a) - half_w + soft, 0), np.maximum(np.abs(b) - half_h + soft, 0)) / soft
    m = np.clip(1 - q, 0, 1)
    m = m * m * (3 - 2 * m) * (front > 0)
    hot = 1 - falloff * np.clip(np.hypot(a / half_w, b / half_h), 0, 1) ** 2
    return (m * hot * value)[..., None] * np.array(tint)


def studio(sun=2.75, env=1.0):
    """One sun for shadows, a painted infinitely distant studio for fill and reflections.

    Both are at infinity, so every part looks the same at every place of the picture. That is what lets
    one knob strip fit all positions. The sun itself is hidden from reflections; its mirror image is the
    warm softbox of the environment.
    """
    s = bpy.context.scene
    h, w = 768, 1536
    v = (np.arange(h) + 0.5) / h
    u = (np.arange(w) + 0.5) / w
    phi = (0.5 - u) * 2 * math.pi
    th = (v - 0.5) * math.pi
    D = np.empty((h, w, 3))
    D[..., 0] = np.cos(th)[:, None] * np.cos(phi)[None, :]
    D[..., 1] = np.cos(th)[:, None] * np.sin(phi)[None, :]
    D[..., 2] = np.sin(th)[:, None]
    z = D[..., 2]
    room = 0.030 + 0.10 * np.clip(z, 0, 1) ** 1.5
    E = room[..., None] * np.array([0.92, 1.0, 1.02])
    if VIEW == "floor":
        E += _softbox(D, (-0.60, 0.50, 0.62), 25, 17, 5, 10.5, (1.0, 0.93, 0.83))            # key softbox
        E += _softbox(D, (-0.22, 0.52, 0.82), 34, 26, 26, 0.95, (1.0, 0.96, 0.90), 0.8)       # its bounce on the ceiling
        E += _softbox(D, (0.93, 0.18, 0.30), 6, 34, 4, 3.4, (0.80, 0.91, 1.0))                # cool rim strip, right
        E += _softbox(D, (0.15, -0.90, 0.40), 48, 12, 11, 0.75, (0.93, 0.97, 1.0))            # low card on the player's side
        E += _softbox(D, (-0.95, -0.25, 0.18), 8, 22, 6, 0.9, (1.0, 0.90, 0.78))              # lamp on the workbench, left
        E += _softbox(D, (-0.25, 0.95, 0.30), 48, 7, 4, 4.2, (1.0, 0.95, 0.88))               # strip behind the device: top edges
        E += _softbox(D, (-0.36, 0.50, 0.79), 7, 13, 2, 3.2, (1.0, 0.97, 0.92), 0.2, 0.5)     # small window for domed chrome
    else:                                                  # the camera looks from above, so mirrors look lower
        E += _softbox(D, (-0.60, 0.36, 0.71), 25, 17, 5, 10.5, (1.0, 0.93, 0.83))        # key softbox
        E += _softbox(D, (-0.24, 0.16, 0.95), 34, 26, 26, 2.75, (1.0, 0.96, 0.90), 0.8)   # large card behind the camera
        E += _softbox(D, (0.93, 0.18, 0.30), 6, 34, 4, 3.0, (0.80, 0.91, 1.0))            # cool rim strip, right
        E += _softbox(D, (-0.95, -0.05, 0.30), 8, 22, 6, 0.7, (1.0, 0.90, 0.78))          # weak lamp, left
        E += _softbox(D, (-0.25, 0.95, 0.18), 50, 9, 4, 4.0, (1.0, 0.95, 0.88))           # overhead strip: front top edges
        E += _softbox(D, (-0.25, 0.42, -0.87), 62, 12, 6, 5.2, (1.0, 0.95, 0.88))         # behind and above: the top face
        E += _softbox(D, (-0.36, 0.26, 0.89), 7, 13, 2, 3.2, (1.0, 0.97, 0.92), 0.2, 0.5)  # small window for domed chrome
    img = bpy.data.images.new("studio", w, h, alpha=False, float_buffer=True)
    img.colorspace_settings.name = "Linear Rec.709"
    px = np.ones((h, w, 4), np.float32)
    px[..., :3] = E
    img.pixels.foreach_set(px.ravel())
    img.pack()
    world = bpy.data.worlds.new("studio")
    s.world = world
    world.use_nodes = True
    t = world.node_tree
    t.nodes.clear()
    tex = t.nodes.new("ShaderNodeTexEnvironment")
    tex.image = img
    bg = t.nodes.new("ShaderNodeBackground")
    bg.inputs["Strength"].default_value = env
    out = t.nodes.new("ShaderNodeOutputWorld")
    t.links.new(tex.outputs["Color"], bg.inputs["Color"])
    t.links.new(bg.outputs["Background"], out.inputs["Surface"])
    world.cycles.sampling_method = "MANUAL"
    world.cycles.sample_map_resolution = 1024
    L = bpy.data.objects.new("Key", bpy.data.lights.new("Key", "SUN"))
    L.data.energy = sun
    L.data.angle = math.radians(13)
    L.data.color = (1.0, 0.94, 0.85)
    d = Vector((-0.44, 0.42, 0.80) if VIEW == "floor" else (-0.42, 0.62, 0.66)).normalized()
    L.rotation_euler = d.to_track_quat("Z", "Y").to_euler()
    L.visible_glossy = False
    s.collection.objects.link(L)
    return L, bg


# ---- shader helper ---------------------------------------------------------------------------------

class Mat:
    """Thin wrapper that lets a node tree be written as expressions."""

    def __init__(self, name):
        self.m = bpy.data.materials.new(name)
        self.m.use_nodes = True
        self.t = self.m.node_tree
        self.t.nodes.clear()
        self.out = self.t.nodes.new("ShaderNodeOutputMaterial")

    def put(self, node, key, v):
        sock = node.inputs[key]
        if isinstance(v, bpy.types.NodeSocket):
            self.t.links.new(v, sock)
        else:
            if hasattr(sock.default_value, "__len__") and not hasattr(v, "__len__"):
                v = (v,) * len(sock.default_value)
            sock.default_value = v

    def n(self, kind, ins=None, **props):
        node = self.t.nodes.new("ShaderNode" + kind)
        for k, v in props.items():
            setattr(node, k, v)
        for k, v in (ins or {}).items():
            self.put(node, k, v)
        return node

    def math(self, op, a, b=0.0, c=0.0, clamp=False):
        return self.n("Math", {0: a, 1: b, 2: c}, operation=op, use_clamp=clamp).outputs[0]

    def vec(self, op, a, b=(0, 0, 0), scale=None):
        nd = self.n("VectorMath", {0: a, 1: b}, operation=op)
        if scale is not None:
            self.put(nd, "Scale", scale)
        return nd.outputs["Value"] if op in ("LENGTH", "DOT_PRODUCT", "DISTANCE") else nd.outputs["Vector"]

    def step(self, x, a, b, lo=0.0, hi=1.0):
        return self.n("MapRange", {"Value": x, "From Min": a, "From Max": b, "To Min": lo, "To Max": hi},
                      interpolation_type="SMOOTHSTEP").outputs["Result"]

    def col(self, fac, a, b):
        nd = self.n("Mix", data_type="RGBA")
        self.put(nd, 0, fac)
        self.put(nd, 6, a)
        self.put(nd, 7, b)
        return nd.outputs[2]

    def xyz(self, v):
        o = self.n("SeparateXYZ", {0: v}).outputs
        return o[0], o[1], o[2]

    def join(self, x, y, z):
        return self.n("CombineXYZ", {0: x, 1: y, 2: z}).outputs[0]

    def obj(self):
        return self.n("TexCoord").outputs["Object"]

    def pos(self):
        return self.n("NewGeometry").outputs["Position"]

    def normal(self):
        return self.n("NewGeometry").outputs["Normal"]

    def noise(self, v, scale, detail=2.0, rough=0.5, dims="3D", w=None):
        nd = self.n("TexNoise", {"Scale": scale, "Detail": detail, "Roughness": rough}, noise_dimensions=dims)
        if dims == "1D":
            self.put(nd, "W", w)
        else:
            self.put(nd, "Vector", v)
        return nd.outputs[0]

    def bump(self, height, distance, normal=None, strength=1.0):
        nd = self.n("Bump", {"Strength": strength, "Distance": distance, "Height": height})
        if normal is not None:
            self.put(nd, "Normal", normal)
        return nd.outputs[0]

    def bsdf(self, **ins):
        nd = self.n("BsdfPrincipled")
        for k, v in ins.items():
            self.put(nd, k.replace("_", " "), v)
        return nd.outputs[0]

    def surface(self, sock):
        self.t.links.new(sock, self.out.inputs["Surface"])
        return self.m

    def image(self, path, vector, colour=False):
        img = bpy.data.images.load(path, check_existing=True)
        img.colorspace_settings.name = "sRGB" if colour else "Non-Color"
        nd = self.n("TexImage", {"Vector": vector}, interpolation="Cubic", extension="CLIP")
        nd.image = img
        return self.n("SeparateColor", {0: nd.outputs["Color"]}).outputs

    def print_uv(self, x0, y0, w, h, z=0.0):
        """Texture coordinates of a print that covers the layout rectangle, lying at height z."""
        x, y, _ = self.xyz(self.pos())
        u = self.math("DIVIDE", self.math("SUBTRACT", x, x0), w)
        up = self.math("ADD", self.math("MULTIPLY", y, CT), z * ST + y0)
        v = self.math("ADD", self.math("DIVIDE", up, h), 1.0)
        return self.join(u, v, 0.0)


def _crown(M, cx, cy, hw, hh, k):
    """Normal of a slightly domed face: cast and painted boxes are never optically flat."""
    x, y, _ = M.xyz(M.pos())
    nx = M.math("MULTIPLY", M.math("DIVIDE", M.math("SUBTRACT", x, cx), hw), k)
    ny = M.math("MULTIPLY", M.math("DIVIDE", M.math("SUBTRACT", y, cy), hh), k)
    return M.vec("NORMALIZE", M.vec("ADD", M.normal(), M.join(nx, ny, 0.0)))


# ---- materials -------------------------------------------------------------------------------------

def mat_enamel(colour, ink, line_col, prt, rect, crown=0.05, sheen=0.034):
    """Gloss enamel over a die-cast box with a two-colour silk-screen print.

    prt is a picture with R = lettering and scales, G = contour lines; rect its layout rectangle."""
    M = Mat("enamel")
    p = M.pos()
    x0, y0, w, h = rect
    r, g, b = M.image(prt, M.print_uv(x0, y0, w, h))[:3]
    px, py, _ = M.xyz(p)
    fh = pedal_face_h(h) / CT
    dx = M.math("SUBTRACT", w / 2, M.math("ABSOLUTE", M.math("SUBTRACT", px, x0 + w / 2)))
    dy = M.math("SUBTRACT", fh / 2, M.math("ABSOLUTE", M.math("ADD", py, DRAFT + fh / 2)))
    face = M.step(M.n("Math", {0: dx, 1: dy, 2: 8.0}, operation="SMOOTH_MIN").outputs[0], 9.0, 17.0)
    cloud = M.noise(p, 0.012, 3)
    base = M.col(M.step(cloud, 0.3, 0.7), mix(colour, (0, 0, 0, 1), 0.07), mix(colour, (1, 1, 1, 1), 0.02))
    # screen ink is not perfectly opaque; tiny pinholes let the enamel through
    pin = M.step(M.noise(p, 1.9, 3, 0.65), 0.24, 0.36)
    ink_r = M.math("MULTIPLY", r, M.math("ADD", 0.95, M.math("MULTIPLY", pin, 0.05)))
    ink_g = M.math("MULTIPLY", g, M.math("ADD", 0.80, M.math("MULTIPLY", pin, 0.20)))
    c = M.col(ink_g, base, line_col)
    c = M.col(ink_r, c, ink)
    c = M.col(M.math("MULTIPLY", b, 0.30), c, mix(colour, (1, 1, 1, 1), 0.45))            # hairline scratches turn pale
    any_ink = M.math("MAXIMUM", r, g)
    nrm = _crown(M, x0 + w / 2, -(y0 + h / 2) / CT, w / 2, h / 2 / CT, crown)
    peel = M.noise(p, 0.16, 2, 0.45)
    speck = M.step(M.noise(p, 0.55, 1), 0.74, 0.80)                                    # rare dust nibs under the paint
    hgt = M.math("ADD", M.math("MULTIPLY", peel, 0.24), M.math("MULTIPLY", speck, 0.10))
    hgt = M.math("MULTIPLY", hgt, face)                                                 # edges stay perfectly smooth
    n_coat = M.bump(hgt, 0.42, nrm)
    n_ink = M.bump(any_ink, 0.16, n_coat)
    n_coat = M.bump(b, -0.05, n_coat)
    n_ink = M.bump(b, -0.05, n_ink)
    smear = M.step(M.noise(M.vec("MULTIPLY", p, (1.0, 0.35, 1.0)), 0.03, 4, 0.6), 0.35, 0.75)
    coat_r = M.math("ADD", M.math("MULTIPLY", M.math("MULTIPLY", smear, face), 0.10), 0.07)
    coat_r = M.math("ADD", coat_r, M.math("MULTIPLY", any_ink, 0.22))
    sh = M.bsdf(Base_Color=c, Roughness=0.42, Normal=n_ink, Coat_Weight=M.math("SUBTRACT", 1.0, M.math("MULTIPLY", any_ink, 0.85)),
                Specular_IOR_Level=M.math("SUBTRACT", 0.4, M.math("MULTIPLY", any_ink, 0.25)),
                Coat_Roughness=coat_r, Coat_IOR=1.52, Coat_Normal=n_ink)
    # wide reflection of a workshop window: fades over the face, its border wobbles with the orange peel
    x, y, _ = M.xyz(p)
    nx, ny, _ = M.xyz(n_coat)
    t = M.math("ADD", M.math("MULTIPLY", M.math("DIVIDE", M.math("SUBTRACT", x, x0), w), 0.62),
               M.math("MULTIPLY", M.math("DIVIDE", y, -(y0 + h) / CT), 0.80))
    t = M.math("ADD", t, M.math("MULTIPLY", M.math("SUBTRACT", nx, ny), 1.3))
    glare = M.math("MULTIPLY", M.math("MULTIPLY", M.step(t, 0.95, 0.05), face), sheen)
    glare = M.math("MULTIPLY", glare, M.math("SUBTRACT", 1.0, M.math("MULTIPLY", r, 0.7)))
    em = M.n("Emission", {"Color": (1.0, 0.955, 0.89, 1), "Strength": glare}).outputs[0]
    return M.surface(M.n("AddShader", {0: sh, 1: em}).outputs[0])


def mat_steel(name="steel", base=(0.66, 0.65, 0.63, 1), rough=0.13, bevel=0.35, scuff=0.12):
    """Polished or lightly used plated steel."""
    M = Mat(name)
    o = M.obj()
    nz = M.step(M.noise(o, 0.35, 5, 0.65), 0.35, 0.75)
    fine = M.noise(o, 2.6, 2)
    r = M.math("ADD", M.math("MULTIPLY", nz, scuff), rough)
    nrm = M.n("Bevel", {"Radius": bevel}, samples=8).outputs[0] if bevel else M.normal()
    nrm = M.bump(fine, 0.012, nrm)
    return M.surface(M.bsdf(Base_Color=base, Metallic=1.0, Roughness=r, Normal=nrm))


def mat_spun(name, base=(0.72, 0.71, 0.69, 1), rough=0.26, aniso=0.75, groove=0.05, pointer=None):
    """Lathe-turned metal: concentric grooves, radial anisotropy. pointer = (half width, r0, r1, colour)."""
    M = Mat(name)
    x, y, _ = M.xyz(M.obj())
    rad = M.math("SQRT", M.math("ADD", M.math("MULTIPLY", x, x), M.math("MULTIPLY", y, y)))
    g = M.noise(None, 2.3, 4, 0.7, "1D", rad)
    n = M.bump(g, groove)
    tan = M.n("Tangent", direction_type="RADIAL", axis="Z").outputs[0]
    col, met, ro = base, 1.0, rough
    if pointer:
        hw, r0, r1, pc = pointer
        side = M.step(M.math("ABSOLUTE", x), hw + 0.12, hw - 0.12)
        m = M.math("MULTIPLY", side, M.math("MULTIPLY", M.step(y, r0 - 0.12, r0 + 0.12), M.step(y, r1 + 0.12, r1 - 0.12)))
        col, met = M.col(m, base, pc), M.math("SUBTRACT", 1.0, m)
        ro = M.math("ADD", rough, M.math("MULTIPLY", m, 0.2))
        n = M.bump(M.math("SUBTRACT", 1.0, m), 0.35, n)
    return M.surface(M.bsdf(Base_Color=col, Metallic=met, Roughness=ro, Anisotropic=aniso, Tangent=tan, Normal=n))


def mat_phenolic(name="phenolic", colour=(0.0085, 0.0083, 0.0080, 1), rough=0.20, pointer=None):
    """Black moulded knob plastic, optionally with an inlaid pointer line painted from r0 outwards."""
    M = Mat(name)
    o = M.obj()
    x, y, _ = M.xyz(o)
    wear = M.step(M.noise(o, 0.16, 4, 0.6), 0.35, 0.72)
    r = M.math("ADD", M.math("MULTIPLY", wear, 0.13), rough)
    n = M.bump(M.noise(o, 1.5, 3, 0.6), 0.035)
    col = colour
    if pointer:
        hw, r0, pc = pointer
        m = M.math("MULTIPLY", M.step(M.math("ABSOLUTE", x), hw + 0.14, hw - 0.14), M.step(y, r0 - 0.12, r0 + 0.12))
        col = M.col(m, colour, pc)
        r = M.math("ADD", r, M.math("MULTIPLY", m, 0.16))
        n = M.bump(M.math("SUBTRACT", 1.0, m), 0.25, n)
    return M.surface(M.bsdf(Base_Color=col, Roughness=r, Normal=n, IOR=1.55))


def mat_plain(name, colour, rough=0.5, metallic=0.0, **kw):
    M = Mat(name)
    return M.surface(M.bsdf(Base_Color=colour, Roughness=rough, Metallic=metallic, **kw))


# ---- geometry --------------------------------------------------------------------------------------

def add_mesh(name, verts, faces, mat=None, sharp=None, coll=None):
    me = bpy.data.meshes.new(name)
    me.from_pydata([tuple(map(float, v)) for v in verts], [], faces)
    me.update()
    me.shade_smooth()
    if sharp:
        me.set_sharp_from_angle(angle=math.radians(sharp))
    ob = bpy.data.objects.new(name, me)
    for m in (mat if isinstance(mat, (list, tuple)) else [mat]):
        if m:
            me.materials.append(m)
    (coll or bpy.context.scene.collection).objects.link(ob)
    return ob


def fillet(pts, n=7):
    """Profile [(r, z, fillet radius)] to a dense polyline. Support points keep flats optically flat."""
    P = [np.array(p[:2], float) for p in pts]
    out = [P[0]]
    for i in range(1, len(P) - 1):
        a, b, c = P[i - 1], P[i], P[i + 1]
        R = pts[i][2] if len(pts[i]) > 2 else 0
        u, v = a - b, c - b
        lu, lv = np.linalg.norm(u), np.linalg.norm(v)
        u, v = u / lu, v / lv
        ang = math.acos(np.clip(u @ v, -1, 1))
        if R <= 0 or ang > math.pi - 0.02:
            e = min(0.05, lu * 0.2, lv * 0.2)
            out += [b + u * e, b, b + v * e]
            continue
        d = min(R / math.tan(ang / 2), lu * 0.48, lv * 0.48)
        R = d * math.tan(ang / 2)
        ctr = b + (u + v) / np.linalg.norm(u + v) * (R / math.sin(ang / 2))
        p0, p1 = b + u * d, b + v * d
        e = min(0.25 * d, 0.4)
        out.append(p0 + u * e)
        a0 = math.atan2(*(p0 - ctr)[::-1])
        a1 = math.atan2(*(p1 - ctr)[::-1])
        da = (a1 - a0 + math.pi) % (2 * math.pi) - math.pi
        out += [ctr + R * np.array([math.cos(a0 + da * k / n), math.sin(a0 + da * k / n)]) for k in range(n + 1)]
        out.append(p1 + v * e)
    out.append(P[-1])
    return np.array(out)


def lathe(name, pts, mat, segs=160, mod=None, loc=(0, 0, 0), sharp=None, n=7, coll=None):
    """Turn a profile around Z. mod(theta array, r, z) -> radius array gives flutes, knurls and hexagons."""
    prof = fillet(pts, n)
    th = np.linspace(0, 2 * math.pi, segs, endpoint=False)
    verts, faces, rings = [], [], []
    for r, z in prof:
        if r < 1e-6:
            rings.append([len(verts)])
            verts.append((0, 0, z))
            continue
        rr = mod(th, r, z) if mod else np.full(segs, r)
        k = len(verts)
        rings.append(list(range(k, k + segs)))
        verts += list(zip(rr * np.cos(th), rr * np.sin(th), np.full(segs, z)))
    for a, b in zip(rings[:-1], rings[1:]):
        if len(a) == 1 and len(b) == 1:
            continue
        for i in range(segs):
            j = (i + 1) % segs
            if len(a) == 1:
                faces.append((a[0], b[j], b[i])[::-1])
            elif len(b) == 1:
                faces.append((a[i], a[j], b[0]))
            else:
                faces.append((a[i], a[j], b[j], b[i]))
    ob = add_mesh(name, verts, faces, mat, sharp, coll)
    ob.location = loc
    return ob


def rrect(w, h, r, cx=0.0, cy=0.0, n=14):
    """Counter-clockwise rounded rectangle, 4 * (n + 3) points, straight sides supported near the corners."""
    r = max(min(r, w / 2 - 1e-3, h / 2 - 1e-3), 1e-3)
    pts = []
    for k, (sx, sy) in enumerate(((1, 1), (-1, 1), (-1, -1), (1, -1))):
        a0 = k * math.pi / 2
        ox, oy = cx + sx * (w / 2 - r), cy + sy * (h / 2 - r)
        arc = [(ox + r * math.cos(a0 + math.pi / 2 * i / n), oy + r * math.sin(a0 + math.pi / 2 * i / n)) for i in range(n + 1)]
        e = min(0.5, r * 0.2)
        t0, t1 = a0 - math.pi / 2, a0 + math.pi
        pts.append((arc[0][0] + e * math.cos(t0), arc[0][1] + e * math.sin(t0)))
        pts += arc
        pts.append((arc[-1][0] + e * math.cos(t1), arc[-1][1] + e * math.sin(t1)))
    return np.array(pts)


def loft(name, loops, mat, cap_top=True, cap_bottom=False, sharp=None):
    """Skin over loops [(outline xy, z)], bottom to top."""
    n = len(loops[0][0])
    verts, faces = [], []
    for o, z in loops:
        verts += [(p[0], p[1], z) for p in o]
    for k in range(len(loops) - 1):
        for i in range(n):
            j = (i + 1) % n
            faces.append((k * n + i, k * n + j, (k + 1) * n + j, (k + 1) * n + i))
    if cap_top:
        faces.append(tuple(range((len(loops) - 1) * n, len(loops) * n)))
    if cap_bottom:
        faces.append(tuple(range(n))[::-1])
    return add_mesh(name, verts, faces, mat, sharp)


def box_shell(name, w, h, corner, profile, mat, cx=0.0, cy=0.0, cap=True, **kw):
    """Rounded box from a profile [(outset, z, fillet)]: outset 0 is the w x h outline."""
    loops = [(rrect(w + 2 * d, h + 2 * d, max(corner + d, 0.4), cx, cy), z) for d, z in fillet(profile, 9)]
    return loft(name, loops, mat, cap_top=cap, **kw)


def hex_mod(across_flats, chamfer_z=None, chamfer=0.0):
    a = across_flats / 2

    def f(th, r, z):
        d = np.abs((th + math.pi / 6) % (math.pi / 3) - math.pi / 6)
        return np.minimum(a / np.cos(d), r)
    return f


def group(name, objs, loc=(0, 0, 0)):
    e = bpy.data.objects.new(name, None)
    bpy.context.scene.collection.objects.link(e)
    for o in objs:
        o.parent = e
    e.location = loc
    return e


def leaves(ob):
    out = [ob] if ob.type != "EMPTY" else []
    for c in ob.children:
        out += leaves(c)
    return out


def hide_from_camera(ob):
    for o in leaves(ob):
        o.visible_camera = False


# ---- knobs -----------------------------------------------------------------------------------------

def knob_pedal(size=46):
    """Fluted black knob, turned aluminium cap sunk into the top, inlaid pointer. Straight up at 0 degrees."""
    k = size / 46.0
    cream = lin("#F4EDDD")
    black = mat_phenolic("knob_black", pointer=(1.5 * k, 13.0 * k, cream))

    def flutes(th, r, z):
        c = 0.5 + 0.5 * np.cos(th * 18)
        depth = 1.55 * k * np.clip((z / k - 2.6) / 1.6, 0, 1) * np.clip((24.6 - z / k) / 1.6, 0.25, 1) if r > 16 * k else 0
        return r - depth * (1 - np.sqrt(np.clip(1 - c ** 2 * 0.98, 0, 1)))
    p = [(0, 0.5), (21.2, 0.5, 0), (22.6, 1.0, 0.4), (22.6, 2.6, 0.6), (20.6, 3.6, 0.5), (18.6, 24.4, 1.9),
         (15.4, 25.0, 0.5), (14.6, 23.9, 0.2), (0, 23.9)]
    body = lathe("body", [(a[0] * k, a[1] * k) + tuple(v * k for v in a[2:]) for a in p], black, 432, flutes)
    cap_m = mat_spun("cap", pointer=(1.25 * k, 2.2 * k, 14 * k, (0.012, 0.012, 0.012, 1)))
    c = [(14.3, 23.6), (14.3, 24.4, 0.35), (13.6, 24.75, 0.3), (12.6, 24.55, 0.3), (0, 24.15)]
    cap = lathe("cap", [(a[0] * k, a[1] * k) + tuple(v * k for v in a[2:]) for a in c], cap_m, 160)
    return group("knob_pedal", [body, cap])


def knob_300(size=64):
    """Big skirted amplifier knob: scalloped drum, polished cap with a black line, pointer over the skirt."""
    k = size / 64.0
    cream = lin("#F4EDDD")
    black = mat_phenolic("knob300_black", rough=0.2, pointer=(1.5 * k, 16.4 * k, cream))

    def scallop(th, r, z):
        if r < 17.5 * k or z < 6.2 * k:
            return np.full(th.shape, r)
        c = np.abs(((th * 12 / (2 * math.pi)) + 0.5) % 1 - 0.5) * 2         # 0 in the middle of a lobe
        dip = np.clip((c - 0.55) / 0.45, 0, 1) ** 1.5
        return r - 2.1 * k * dip * np.clip((z / k - 6.2) / 2.5, 0, 1)
    p = [(0, 0.6), (30.6, 0.6, 0), (31.6, 1.2, 0.4), (31.6, 2.6, 0.7), (24.6, 6.4, 1.6), (22.6, 9.0, 1.2), (21.0, 28.0, 2.2),
         (17.4, 28.6, 0.4), (16.9, 27.4, 0.2), (0, 27.4)]
    body = lathe("body", [(a[0] * k, a[1] * k) + tuple(v * k for v in a[2:]) for a in p], black, 480, scallop)
    cap_m = mat_spun("cap300", base=(0.70, 0.69, 0.67, 1), rough=0.2, aniso=0.8, groove=0.035,
                     pointer=(1.35 * k, 4 * k, 16.4 * k, (0.012, 0.012, 0.012, 1)))
    c = [(16.6, 27.0), (16.6, 28.5, 0.5), (15.4, 29.3, 0.6), (13.8, 29.0, 0.4), (0, 29.6)]
    cap = lathe("cap", [(a[0] * k, a[1] * k) + tuple(v * k for v in a[2:]) for a in c], cap_m, 192)
    return group("knob_300", [body, cap])


def knob_drive(size=64):
    """Machined gun-metal knob: straight knurl, bright diamond-cut chamfer, milled pointer slot."""
    k = size / 64.0
    gun = (0.085, 0.09, 0.094, 1)
    cream = lin("#F4EDDD")
    top_m = mat_spun("gun_top", base=(0.16, 0.168, 0.172, 1), rough=0.3, aniso=0.7, groove=0.05, pointer=(1.5 * k, 9 * k, 40 * k, cream))
    side_m = mat_spun("gun_side", base=gun, rough=0.34, aniso=0.0, groove=0.0, pointer=(1.5 * k, 9 * k, 40 * k, cream))
    cut_m = mat_spun("gun_cut", base=(0.74, 0.74, 0.73, 1) if VIEW == "floor" else (0.34, 0.345, 0.35, 1), rough=0.12 if VIEW == "floor" else 0.30, aniso=0.5, groove=0.01, pointer=(1.5 * k, 9 * k, 40 * k, cream))

    def knurl(th, r, z):
        a = np.clip((z / k - 4.6) / 0.8, 0, 1) * np.clip((21.4 - z / k) / 0.8, 0, 1)
        t = np.abs((th * 72 / (2 * math.pi)) % 1 - 0.5) * 2
        return r - 0.95 * k * a * t
    s = [(27.5, 0.6, 0), (28.6, 1.0, 0.3), (28.6, 3.4, 0.4), (30.8, 4.4, 0.4), (30.8, 21.6, 0.3), (30.0, 22.4)]
    c = [(30.0, 22.4), (27.7, 24.7)]
    t = [(27.7, 24.7), (26.9, 24.6, 0.2), (26.0, 23.9, 0.4), (6.0, 23.4, 1.5), (0, 23.4)]
    f = lambda q: [(a[0] * k, a[1] * k) + tuple(v * k for v in a[2:]) for a in q]
    return group("knob_drive", [lathe("side", f(s), side_m, 864, knurl), lathe("cut", f(c), cut_m, 256),
                                lathe("top", f(t), top_m, 256)])


# ---- switches, lamps, fasteners ---------------------------------------------------------------------

def nut(af, height, mat, bore, z=0.0, turn=0.0):
    c = af / 2 / math.cos(math.pi / 6)
    p = [(c * 0.94, z), (c * 1.0, z + height * 0.10, 0), (c * 1.0, z + height * 0.76, 0), (af / 2 * 0.985, z + height, 0),
         (bore + 0.7, z + height, 0), (bore, z + height - 0.7, 0), (bore, z)]
    ob = lathe("nut", p, mat, 360, hex_mod(af), sharp=22, n=2)
    ob.rotation_euler = (0, 0, turn)
    return ob


def washer(r_out, r_in, h, mat, z=0.0):
    return lathe("washer", [(r_out, z), (r_out, z + h, 0.3), (r_in, z + h, 0.3), (r_in, z)], mat, 128)


def thread(r, z0, z1, pitch, mat, depth=0.45):
    p, z = [(r - depth, z0)], z0
    while z + pitch < z1:
        p += [(r, z + pitch * 0.5, 0.12), (r - depth, z + pitch, 0.08)]
        z += pitch
    p += [(r - depth, z1 - 0.3, 0), (r - depth - 0.8, z1, 0)]
    return lathe("thread", p, mat, 96)


def footswitch(size=42, pressed=False):
    """Latching stomp switch: washer, chamfered nut, threaded bush, polished plunger."""
    k = size / 42.0
    chrome = mat_steel("chrome", (0.74, 0.73, 0.71, 1), 0.055, 0.0, 0.07)
    plate = mat_steel("nickel", (0.60, 0.585, 0.55, 1), 0.17, 0.5, 0.14)
    dark = mat_plain("gap", (0.01, 0.01, 0.01, 1), 0.7)
    dz = -4.2 * k if pressed else 0.0
    parts = [washer(20.4 * k, 11 * k, 1.3 * k, plate), nut(35.0 * k, 6.6 * k, plate, 12.6 * k, 1.3 * k, 0.21),
             thread(12.5 * k, 6.0 * k, 11.4 * k, 1.25 * k, plate),
             lathe("ring", [(11.7 * k, 11.2 * k), (11.4 * k, 11.7 * k, 0.2), (8.4 * k, 11.7 * k, 0.2), (8.4 * k, 6 * k)], plate, 128),
             lathe("hole", [(8.6 * k, 8 * k), (0, 8 * k)], dark, 48)]
    p = [(7.4, 8), (7.4, 17.4, 0.6), (11.6, 18.6, 0.9), (12.4, 20.2, 0.9), (12.4, 24.4, 1.8), (9.6, 26.9, 4.0), (0, 28.4)]
    pl = lathe("plunger", [(a[0] * k, a[1] * k) + tuple(v * k for v in a[2:]) for a in p], chrome, 192)
    pl.location.z = dz
    return group("foot", parts + [pl])


def bat_toggle(size=26, state=2):
    """Mini toggle switch. state 0 = down, 1 = middle, 2 = up."""
    k = size / 26.0
    chrome = mat_steel("chrome_bat", (0.80, 0.79, 0.77, 1), 0.17, 0.0, 0.08)
    plate = mat_steel("nickel_bat", (0.60, 0.585, 0.55, 1), 0.17, 0.4, 0.14)
    dark = mat_plain("gap", (0.008, 0.008, 0.008, 1), 0.6)
    parts = [washer(12.9 * k, 7 * k, 0.9 * k, plate), nut(21.5 * k, 4.0 * k, plate, 7.6 * k, 0.9 * k, 0.36),
             thread(7.5 * k, 4.6 * k, 9.6 * k, 1.0 * k, plate, 0.36),
             lathe("collar", [(7.0 * k, 9.4 * k), (6.7 * k, 9.9 * k, 0.2), (4.7 * k, 9.9 * k, 0.4), (4.0 * k, 7.4 * k)], plate, 96),
             lathe("hole", [(4.4 * k, 7.6 * k), (0, 7.6 * k)], dark, 48)]
    p = [(0, -3), (2.0, -3), (2.05, 3, 0.5), (2.35, 8, 3), (3.5, 19.5, 6), (3.75, 23.0, 2.4), (2.0, 25.8, 1.6), (0, 26.2)]
    lever = lathe("lever", [(a[0] * k, a[1] * k) + tuple(v * k for v in a[2:]) for a in p], chrome, 96)
    lever.location = (0, 0, 8.4 * k)
    swing = 21 if VIEW == "floor" else 31                    # seen from above the lever is foreshortened: it swings wider
    lever.rotation_euler = (math.radians({0: swing, 1: 0, 2: -swing}[state]), 0, 0)
    return group("bat", parts + [lever])


def lamp(size=15, lit=False):
    """5 mm lamp in a turned bezel."""
    k = size / 15.0
    ring = mat_steel("bezel", (0.66, 0.645, 0.61, 1), 0.10, 0.0, 0.08)
    parts = [lathe("bezel", [(a * k, b * k) + tuple(v * k for v in c) for a, b, *c in
                             [(7.5, 0), (7.5, 1.3, 0.5), (6.5, 2.7, 0.8), (5.5, 2.5, 0.4), (4.9, 0.6)]], ring, 128)]
    parts.append(lathe("lens", [(5.05 * k, 0.5 * k), (5.0 * k, 1.8 * k, 0.6 * k), (3.6 * k, 4.6 * k, 2.4 * k), (0, 5.2 * k)],
                       mat_lens(lit, 5.0 * k), 96))
    return group("lamp", parts)


def mat_lens(lit, radius, hot=(1.0, 0.80, 0.46, 1), edge=(1.0, 0.33, 0.035, 1), gain=1.0):
    M = Mat("lens")
    if not lit:
        x, y, _ = M.xyz(M.obj())
        rad = M.math("SQRT", M.math("ADD", M.math("MULTIPLY", x, x), M.math("MULTIPLY", y, y)))
        core = M.step(rad, radius * 0.5, radius * 0.1)
        c = M.col(core, (0.16, 0.052, 0.008, 1), (0.26, 0.11, 0.025, 1))               # the dead chip shows as a paler spot
        return M.surface(M.bsdf(Base_Color=c, Roughness=0.35, Coat_Weight=1.0, Coat_Roughness=0.05, Subsurface_Weight=0.4,
                                Subsurface_Radius=(1.0, 0.35, 0.08), Subsurface_Scale=radius * 0.3))
    x, y, _ = M.xyz(M.obj())
    rad = M.math("SQRT", M.math("ADD", M.math("MULTIPLY", x, x), M.math("MULTIPLY", y, y)))
    f = M.step(rad, radius * 0.98, radius * 0.18)
    c = M.col(f, edge, hot)
    e = M.math("ADD", 1.1 * gain, M.math("MULTIPLY", f, 4.2 * gain))
    return M.surface(M.bsdf(Base_Color=(0.3, 0.1, 0.01, 1), Roughness=0.3, Coat_Weight=1.0, Coat_Roughness=0.05,
                            Emission_Color=c, Emission_Strength=e))


def screw(r=6.5, turn=0.4, mat=None, h=2.4, slot="hex"):
    """Button-head screw with a hexagon socket or a plain slot."""
    mat = mat or mat_steel("screw", (0.56, 0.55, 0.53, 1), 0.16, 0.25, 0.14)
    dark = mat_plain("socket", (0.012, 0.012, 0.012, 1), 0.55, 0.4)
    head = lathe("head", [(r, 0), (r, h * 0.35, 0.3), (r * 0.72, h * 0.92, r * 0.5), (r * 0.46, h, 0.2), (r * 0.42, h - 0.05, 0), (0, h - 0.05)], mat, 96)
    if slot == "hex":
        s = lathe("socket", [(r * 0.44, h + 0.02), (r * 0.40, h + 0.03), (0, h + 0.03)], dark, 6, sharp=20, n=1)
    else:
        w, l = r * 0.16, r * 0.86
        s = add_mesh("slot", [(-l, -w, h * 0.96), (l, -w, h * 0.96), (l, w, h * 0.96), (-l, w, h * 0.96),
                              (-r * .4, -w, h + .04), (r * .4, -w, h + .04), (r * .4, w, h + .04), (-r * .4, w, h + .04)],
                     [(4, 5, 6, 7), (0, 4, 7, 3), (5, 1, 2, 6)], dark, 10)
    s.rotation_euler = (0, 0, turn)
    return group("screw", [head, s])


def jack(side, x, y, z, r=13.0):
    """Socket on the side wall, seen edge-on: nut, washer and plastic collar. side = -1 left, +1 right."""
    steel = mat_steel("jack_steel", (0.60, 0.585, 0.55, 1), 0.16, 0.4, 0.15)
    black = mat_phenolic("jack_black", rough=0.3)
    parts = [lathe("w", [(r, -1), (r, 1.4, 0.4), (r * 0.6, 1.4)], steel, 96), nut(r * 1.62, 4.2, steel, r * 0.5, 1.3, 0.2),
             lathe("c", [(r * 0.62, 3), (r * 0.62, 7.4, 0.8), (r * 0.42, 7.8, 0.4), (r * 0.40, 1)], black, 96)]
    g = group("jack", parts)
    g.rotation_euler = (0, side * math.pi / 2, 0)
    g.location = (x, -y / CT, z)
    return g


# ---- pedal box -------------------------------------------------------------------------------------

PEDAL_DEPTH = 46.0
DRAFT = 2.2


def pedal_face_h(h):
    """Height of the front face in the picture; the rest of h is the visible lower wall."""
    return h - PEDAL_DEPTH * ST - 2 * DRAFT * CT


def pedal_box(w, h, mat, corner=17.0, edge=8.0):
    """Die-cast box with draft, large top radius, bottom plate behind a shadow gap."""
    fh = pedal_face_h(h) / CT
    cx, cy = w / 2, -(DRAFT + fh / 2)
    prof = [(DRAFT, -PEDAL_DEPTH + 5.0), (DRAFT, -PEDAL_DEPTH + 5.8, 0.4), (0, 0, edge), (-edge * 1.6, 0)]
    shell = box_shell("box", w - 2 * DRAFT, fh, corner, prof, mat, cx, cy)
    gap = mat_plain("gap", (0.006, 0.006, 0.006, 1), 0.9)
    box_shell("gap", w - 4 * DRAFT, fh - 2 * DRAFT, corner, [(DRAFT, -PEDAL_DEPTH), (DRAFT, -PEDAL_DEPTH + 6)], gap, cx, cy, cap=False)
    base = mat_steel("base", (0.35, 0.34, 0.33, 1), 0.35, 0.0, 0.15)
    box_shell("base", w - 2 * DRAFT, fh, corner, [(DRAFT - 0.6, -PEDAL_DEPTH), (DRAFT - 0.6, -PEDAL_DEPTH + 3.6, 0.8), (0, -PEDAL_DEPTH + 3.6)], base, cx, cy, cap=False)
    return shell


def floor_plane(y, mat, z0=-700.0, z1=150.0, x0=-3000.0, x1=4000.0):
    """The ground under a standing device. It ends a little in front of it, so the front still mirrors the studio."""
    return add_mesh("stage", [(x0, y, z1), (x1, y, z1), (x1, y, z0), (x0, y, z0)], [(0, 1, 2, 3)], mat)


def stage_plane(z, mat, cx=0, cy=0, size=6000):
    ob = add_mesh("stage", [(cx - size, cy - size, z), (cx + size, cy - size, z), (cx + size, cy + size, z), (cx - size, cy + size, z)],
                  [(0, 1, 2, 3)], mat)
    return ob


# ---- control placement ------------------------------------------------------------------------------

BUILDERS = {
    "knob_pedal": lambda c: knob_pedal(c["size"]),
    "knob_pedal_l": lambda c: knob_pedal(c["size"]),
    "knob_300": lambda c: knob_300(c["size"]),
    "knob_drive": lambda c: knob_drive(c["size"]),
    "foot": lambda c: footswitch(c["size"]),
    "bat": lambda c: bat_toggle(c["size"], 1),
    "bat_s": lambda c: bat_toggle(c["size"], 1),
    "knob_split": lambda c: knob_drive(c["size"]),
    "lamp": lambda c: lamp(c["size"]),
}


def place_controls(dev, z=0.0):
    """Put every control of a device on its place, invisible to the camera: only shadows and reflections stay."""
    cache = {}
    for c in dev["controls"]:
        b = BUILDERS.get(c["sprite"])
        if not b:
            continue
        key = (c["sprite"], c["size"])
        if key not in cache:
            g = b(c)
        else:
            g = clone(cache[key])
        cache.setdefault(key, g)
        g.location = at(c["x"], c["y"], z)
        hide_from_camera(g)
        for o in leaves(g):
            o["control"] = True


# ----------------------------------------------------------------------------------------------------
# Nyzyna 300
# ----------------------------------------------------------------------------------------------------

AMP_DEPTH = 84.0


def mat_covering():
    """Black vinyl covering with a pressed pebble grain."""
    M = Mat("covering")
    p = M.pos()
    warp = M.n("TexNoise", {"Vector": p, "Scale": 0.35, "Detail": 2.0}).outputs[1]
    q = M.vec("ADD", p, M.vec("SCALE", M.vec("SUBTRACT", warp, (0.5, 0.5, 0.5)), scale=2.4))
    e = M.n("TexVoronoi", {"Vector": q, "Scale": 0.40, "Randomness": 0.95}, feature="DISTANCE_TO_EDGE").outputs[0]
    peb = M.step(e, 0.0, 0.26)
    fine = M.noise(p, 1.6, 3, 0.6)
    hgt = M.math("ADD", M.math("MULTIPLY", peb, 0.80), M.math("MULTIPLY", fine, 0.35))
    n = M.bump(hgt, 0.42 if VIEW == "floor" else 0.50)
    dust = M.step(M.noise(p, 0.02, 4, 0.6), 0.45, 0.8)
    c = M.col(M.math("MULTIPLY", M.math("SUBTRACT", 1.0, peb), M.math("ADD", 0.25, M.math("MULTIPLY", dust, 0.5))),
              *((0.0135, 0.0130, 0.0122, 1), (0.034, 0.032, 0.029, 1)) if VIEW == "floor" else ((0.0080, 0.0077, 0.0072, 1), (0.022, 0.0205, 0.0185, 1)))
    r = M.math("ADD", 0.36, M.math("MULTIPLY", M.noise(p, 0.05, 3), 0.16))
    return M.surface(M.bsdf(Base_Color=c, Roughness=r, Normal=n, IOR=1.5, Specular_IOR_Level=0.5 if VIEW == "floor" else 0.36))


def mat_corner(prt, w, h, size=110.0, top=0.0):
    """Nickel-plated steel corners: the whole shell is one mesh, the picture says where there is metal."""
    M = Mat("corner")
    x, y, z = M.xyz(M.pos())
    # distance below the upper front edge as the camera sees it: below 0 on the top face, and on the side walls the
    # sheet ends exactly behind its front edge instead of peeping out
    dn = M.math("SUBTRACT", M.math("SUBTRACT", M.math("MULTIPLY", y, -CT), M.math("MULTIPLY", z, ST)), top)
    u = M.math("MINIMUM", x, M.math("SUBTRACT", w, x))
    v = M.math("MINIMUM", dn, M.math("SUBTRACT", h, dn))
    uv = M.join(M.math("DIVIDE", M.math("MAXIMUM", u, 0.2), size),
                M.math("SUBTRACT", 1.0, M.math("DIVIDE", M.math("MAXIMUM", v, 0.2), size)), 0.0)
    r, g, b = M.image(prt, uv)[:3]
    o = M.pos()
    nz_ = M.step(M.noise(o, 0.10, 5, 0.65), 0.35, 0.75)
    n = M.bump(g, 1.0)
    n = M.bump(b, -0.8, n)
    n = M.bump(M.noise(o, 0.03, 1), 0.10, n)
    n = M.bump(M.noise(o, 1.1, 3), 0.015, n)
    sh = M.bsdf(Base_Color=(0.63, 0.615, 0.585, 1), Metallic=1.0,
                Roughness=M.math("ADD", 0.19, M.math("MULTIPLY", nz_, 0.05)), Normal=n)
    clear = M.n("BsdfTransparent").outputs[0]
    mixn = M.n("MixShader", {0: M.step(r, 0.35, 0.65), 1: clear, 2: sh})
    return M.surface(mixn.outputs[0])


def mat_grille(prt, rect, z):
    M = Mat("grille")
    r, g, b = M.image(prt, M.print_uv(*rect, z=z))[:3]
    p = M.pos()
    x, y, _ = M.xyz(p)
    streak = M.noise(M.vec("MULTIPLY", p, (0.03, 1.6, 1.0)), 1.0, 3, 0.6)
    n = _crown(M, rect[0] + rect[2] / 2, at(0, rect[1] + rect[3] / 2, z)[1], rect[2] / 2, rect[3] / 2, 0.10)
    n = M.bump(M.noise(p, 0.012, 2), 1.6, n)               # rolled sheet is never quite flat
    n = M.bump(g, 0.55, n)
    n = M.bump(streak, 0.05, n)
    rim = M.step(g, 0.95, 0.35)                            # freshly cut edge: bare bright metal
    soot = M.step(b, 0.75, 0.12)                           # heat tint next to the cut
    base = M.col(soot, (0.098, 0.096, 0.093, 1), (0.066, 0.059, 0.053, 1))
    base = M.col(rim, base, (0.33, 0.31, 0.285, 1))
    ro = M.math("ADD", 0.34, M.math("MULTIPLY", streak, 0.14))
    ro = M.math("SUBTRACT", ro, M.math("MULTIPLY", rim, 0.14))
    sh = M.bsdf(Base_Color=base, Metallic=1.0, Roughness=ro, Normal=n, Anisotropic=0.5, Tangent=M.join(1.0, 0.0, 0.0))
    clear = M.n("BsdfTransparent").outputs[0]
    return M.surface(M.n("MixShader", {0: M.step(r, 0.35, 0.65), 1: clear, 2: sh}).outputs[0])


def mat_brushed_panel(prt, rect, z, ink, base=(0.80, 0.78, 0.742, 1)):
    """Horizontally brushed and lacquered aluminium with engraved, paint-filled lettering."""
    M = Mat("panel")
    p = M.pos()
    r, g, b = M.image(prt, M.print_uv(*rect, z=z))[:3]
    s1 = M.noise(M.vec("MULTIPLY", p, (0.010, 2.4, 1.0)), 1.0, 5, 0.75)
    s2 = M.noise(M.vec("MULTIPLY", p, (0.045, 0.9, 1.0)), 1.0, 3, 0.6)
    streak = M.math("ADD", M.math("MULTIPLY", s1, 0.65), M.math("MULTIPLY", s2, 0.35))
    ink_m = M.math("MAXIMUM", r, g)
    n = M.bump(streak, 0.075)
    n = M.bump(M.math("SUBTRACT", 1.0, ink_m), 0.20, n)
    metal = M.col(M.step(streak, 0.30, 0.70), mix(base, (0, 0, 0, 1), 0.20), base)
    smear = M.step(M.noise(p, 0.022, 4, 0.6), 0.4, 0.75)
    ro = M.math("ADD", 0.28, M.math("MULTIPLY", smear, 0.025))
    ro = M.math("ADD", ro, M.math("MULTIPLY", b, 0.12))
    metal = M.col(M.math("MULTIPLY", b, 0.25), metal, (0.82, 0.80, 0.77, 1))
    c = M.col(ink_m, metal, ink)
    tan = M.join(1.0, 0.0, 0.0)
    return M.surface(M.bsdf(Base_Color=c, Metallic=M.math("SUBTRACT", 1.0, ink_m), Roughness=ro, Normal=n,
                            Specular_IOR_Level=0.15, Anisotropic=0.55, Tangent=tan,
                            Coat_Weight=M.math("MULTIPLY", M.math("SUBTRACT", 1.0, ink_m), 0.25), Coat_Roughness=0.12))


def mat_tube_glass():
    """Thin envelope: mirror by Fresnel, otherwise clear. No refraction, so light and shadows pass."""
    M = Mat("glass")
    f = M.n("Fresnel", {"IOR": 1.5}).outputs[0]
    f = M.math("MULTIPLY", f, 1.7, clamp=True)
    gl = M.n("BsdfGlossy", {"Color": (1, 1, 1, 1), "Roughness": 0.02}).outputs[0]
    tr = M.n("BsdfTransparent", {"Color": (0.93, 0.95, 0.94, 1)}).outputs[0]
    return M.surface(M.n("MixShader", {0: f, 1: tr, 2: gl}).outputs[0])


def mat_getter(z0, z1):
    """Silvery getter flash in the dome that fades out downwards."""
    M = Mat("getter")
    o = M.obj()
    z = M.math("ADD", M.xyz(o)[2], M.math("MULTIPLY", M.noise(o, 0.12, 3), 9.0))
    a = M.step(z, z0, z1)
    gl = M.bsdf(Base_Color=(0.40, 0.385, 0.36, 1), Metallic=1.0, Roughness=0.10)
    return M.surface(M.n("MixShader", {0: a, 1: M.n("BsdfTransparent").outputs[0], 2: gl}).outputs[0])


def mat_heat(name, colour, strength, lit, dead=(0.10, 0.095, 0.09, 1)):
    M = Mat(name)
    if lit:
        return M.surface(M.n("Emission", {"Color": colour, "Strength": strength}).outputs[0])
    return M.surface(M.bsdf(Base_Color=dead, Roughness=0.6))


def tube(lit=False):
    """Large beam power tube, about 190 units tall, standing on its base along local Z; the viewer is at -Y."""
    glass, getter = mat_tube_glass(), mat_getter(156, 172)
    black = mat_phenolic("tube_base", rough=0.34)
    plate = mat_plain("anode", (0.038, 0.037, 0.036, 1), 0.46, 0.55)
    nickel = mat_plain("nickel_rod", (0.42, 0.40, 0.37, 1), 0.28, 1.0)
    mica = mat_plain("mica", (0.60, 0.55, 0.46, 1), 0.35)
    slot = mat_plain("slot", (0.004, 0.004, 0.004, 1), 0.8)
    hot = mat_heat("heater", (1.0, 0.31, 0.052, 1), 40.0, lit)
    warm = mat_heat("cathode", (1.0, 0.20, 0.022, 1), 11.0, lit, (0.012, 0.011, 0.010, 1))
    P = []
    P.append(lathe("glass", [(15.5, 20), (16.5, 27, 3), (25.6, 46, 16), (26.4, 100, 200), (25.6, 146, 26), (19.5, 172, 18), (6.0, 184.5, 7),
                             (2.4, 187.0, 2), (1.6, 191, 1), (0, 191.6)], glass, 128, n=12))
    P.append(lathe("getter", [(24.4, 148), (19.0, 170.5, 17), (6.0, 182.6, 7), (0, 184)], getter, 128, n=12))
    P.append(lathe("base", [(0, 0), (19.5, 0, 0), (19.5, 22, 1.6), (17.0, 24.5, 0.8), (15.0, 24.5)], black, 96))
    P.append(lathe("collar", [(20.1, 10), (20.4, 11, 0.4), (20.4, 20, 0.4), (19.8, 21)], nickel, 96))
    for z in (57.0, 137.0):
        P.append(lathe("mica", [(0, z), (23.6, z, 0), (23.6, z + 1.0, 0), (0, z + 1.0)], mica, 72,
                       lambda th, r, zz: r - (1.4 * (np.cos(th * 18) > 0.2) if r > 10 else 0)))
    # anode: folded sheet with side fins, pressed ribs and two inspection slots
    ribs = [(0.0, 60.0)]
    for z in np.arange(66, 132, 11.0):
        ribs += [(0.0, z), (0.95, z + 1.4), (0.95, z + 3.4), (0.0, z + 4.8)]
    ribs.append((0.0, 134.0))
    P.append(loft("anode", [(rrect(33 + 2 * d, 21 + 2 * d, 7), z) for d, z in ribs], plate, sharp=40, cap_bottom=True))
    P.append(loft("fins", [(rrect(45, 1.8, 0.8, n=3), z) for z in (61, 133)], plate, sharp=40, cap_bottom=True))
    for x in (-7.2, 7.2):
        for z0, z1 in ((73.5, 76.2), (84.5, 87.2), (95.5, 98.2), (106.5, 109.2), (117.5, 120.2)):
            for m, w, y in ((slot, 2.0, -10.62), (warm, 0.62, -10.72)):
                P.append(add_mesh("slot", [(x - w, y, z0 - 3.2), (x + w, y, z0 - 3.2), (x + w, y, z1 + 1.0), (x - w, y, z1 + 1.0)], [(0, 1, 2, 3)], m))
    for x, y in ((-19, 0), (19, 0), (-9, 8), (9, 8), (-9, -8), (9, -8)):
        rod = lathe("rod", [(0.85, 26), (0.85, 146), (0, 146.4)], nickel, 12)
        rod.location = (x, y, 0)
        P.append(rod)
    for z in (52.5, 140.5):                                 # cathode ends that stick out of the mica discs
        for x in (-5.5, 5.5):
            c = lathe("cathode", [(0, z - 2.6), (2.0, z - 2.6, 0.6), (2.0, z + 2.6, 0.6), (0, z + 2.6)], hot, 24)
            c.location = (x, -2.0, 0)
            P.append(c)
    ring = lathe("getter_ring", [(7.0, 0), (7.6, 0.6, 0.3), (8.4, 0.6, 0.3), (9.0, 0), (8.4, -0.6, 0.3), (7.6, -0.6, 0.3), (7.0, 0)], nickel, 48)
    ring.location = (0, 0, 151)
    ring.rotation_euler = (0.25, 0.1, 0)
    P.append(ring)
    return group("tube", P)


def jewel(size=32, lit=False):
    """Faceted pilot jewel in a turned bezel."""
    k = size / 32.0
    ring = mat_steel("jewel_bezel", (0.68, 0.665, 0.635, 1), 0.08, 0.0, 0.07)
    parts = [lathe("bezel", [(a * k, b * k) + tuple(v * k for v in c) for a, b, *c in
                             [(16, 0), (16, 2.2, 0.9), (14.4, 4.8, 1.4), (12.6, 4.6, 0.6), (11.8, 1.0)]], ring, 160)]
    M = Mat("jewel_glass")
    glass = M.surface(M.n("BsdfGlass", {"Color": (1.0, 0.42, 0.07, 1), "Roughness": 0.015, "IOR": 1.52}).outputs[0])
    n = 12
    rings = [(11.9, 1.0, 0.0), (11.9, 4.2, 0.0), (10.0, 7.4, 0.5), (6.6, 9.6, 0.0), (3.0, 10.7, 0.5)]
    verts, faces = [], []
    for r, z, o in rings:
        verts += [(r * k * math.cos((i + o) * 2 * math.pi / n), r * k * math.sin((i + o) * 2 * math.pi / n), z * k) for i in range(n)]
    for a in range(len(rings) - 1):
        d = rings[a + 1][2] - rings[a][2]
        for i in range(n):
            j = (i + 1) % n
            A, B = a * n, (a + 1) * n
            if d == 0:
                faces.append((A + i, A + j, B + j, B + i))
            elif d > 0:
                faces += [(A + i, A + j, B + i), (A + j, B + j, B + i)]
            else:
                faces += [(A + i, A + j, B + j), (A + i, B + j, B + i)]
    faces.append(tuple(range((len(rings) - 1) * n, len(rings) * n)))
    faces.append(tuple(range(n))[::-1])
    g = add_mesh("jewel", verts, faces, glass, sharp=2)
    B = Mat("jewel_back")
    if lit:
        x, y, _ = B.xyz(B.obj())
        rad = B.math("SQRT", B.math("ADD", B.math("MULTIPLY", x, x), B.math("MULTIPLY", y, y)))
        f = B.step(rad, 11 * k, 1.5 * k)
        back = B.surface(B.n("Emission", {"Color": (1.0, 0.70, 0.34, 1), "Strength": B.math("ADD", 0.5, B.math("MULTIPLY", f, 5.0))}).outputs[0])
    else:
        back = B.surface(B.bsdf(Base_Color=(0.42, 0.40, 0.37, 1), Metallic=1.0, Roughness=0.32))
    parts += [g, lathe("back", [(11.8 * k, 0.8 * k), (0, 0.5 * k)], back, 64)]
    return group("jewel", parts)


BUILDERS["jewel"] = lambda c: jewel(c["size"])


FEET = 10.0                                                    # height of the rubber feet of standing devices


def covered_case(w, h, depth, recess, prints, inner=22.0, floor=80.0, corner=1.0, radius=22.0, rivets=((19, 16), (50, 15), (15, 50)),
                 rivets_top=((15, 24), (15, 52)), handle=True):
    """Standing wooden box with vinyl covering, a recess in the front, steel corners and rubber feet.

    recess = x0, y0, x1, y1 in the layout. From the top of h: the top face, the front, the feet."""
    top = -depth * ST                                          # picture height of the top face
    H = (h - top - FEET * CT) / CT
    Y0 = -top / CT                                             # world height of the top face; the front plane is z = 0
    cy = Y0 - H / 2
    edge = 7.0 * corner
    cover = mat_covering()
    outer = [(-6, -depth), (0, -depth, 5), (0, 0, edge), (-edge - 1.0, 0)]
    o = [(rrect(w + 2 * d, H + 2 * d, radius + d, w / 2, cy, 16), z) for d, z in fillet(outer, 9)]
    rx0, ry0, rx1, ry1 = recess
    iw, ih, icx, icy = rx1 - rx0, (ry1 - ry0) / CT, (rx0 + rx1) / 2, -(ry0 + ry1) / 2 / CT
    e = min(4.5, (min(rx0, ry0 - top) - edge - 1.0) * 0.8)
    i = [(rrect(iw - 2 * d, ih - 2 * d, 9 - d, icx, icy, 16), z) for d, z in fillet([(-e - 0.4, 0), (0, 0, e), (0, -inner)], 7)]
    loft("case", o + i, cover, cap_top=False, cap_bottom=True)
    wall = mat_plain("inside", (0.020, 0.019, 0.018, 1), 0.7)
    loft("inside", [(rrect(iw - 0.5, ih - 0.5, 8, icx, icy, 16), z) for z in (-inner + 0.5, -min(floor, depth - 4))], wall, cap_top=True)
    # steel corners: three nested shells give the sheet a thickness
    cm = mat_corner(os.path.join(prints, "corner.png"), w, H * CT, 110.0 * corner, top)
    for t in (0.5, 0.9, 1.3):
        so = [(rrect(w + 2 * (d + t), H + 2 * (d + t), radius + d + t, w / 2, cy, 16), z + t if z > -depth * 0.7 else z) for d, z in fillet(outer, 9)]
        so += [(rrect(iw - 2 * d, ih - 2 * d, 9 - d, icx, icy, 16), z + t) for d, z in [(-e - 0.8, 0), (-e - 0.4, 0)]]
        loft("corner", so, cm, cap_top=False)
    rivet = mat_steel("rivet", (0.62, 0.60, 0.57, 1), 0.14, 0.0, 0.15)
    bottom = h - FEET * CT
    for sx in (0, 1):
        for sy in (0, 1):
            for k, (u, v) in enumerate(rivets if sy else rivets_top):
                u, v = u * corner, v * corner
                s = screw(4.6 * corner, 0.5 + 1.3 * k + sx + 2 * sy, rivet, 1.9 * corner, "slot")
                s.location = at(w - u if sx else u, bottom - v if sy else top + v, 1.2)
    rub = mat_plain("rubber", (0.010, 0.010, 0.010, 1), 0.55)
    for x in (w * 0.075, w * 0.925) if w > 600 else (w * 0.17, w * 0.83):
        for z in (-19.0, -depth + 16.0):
            ft = lathe("foot", [(15.5, -1), (14.0, FEET - 1.2, 0), (13.0, FEET, 1.0), (0, FEET)], rub, 64)
            ft.rotation_euler = (math.pi / 2, 0, 0)
            ft.location = (x, Y0 - H, z)
    if handle:
        strap_handle(w / 2, Y0, -depth * 0.52, 236.0 if w > 600 else 150.0)
    bpy.context.scene["floor_y"] = Y0 - H - FEET
    return cover, (iw, ih, icx, icy)


def strap_handle(cx, y, z, length, rise=11.0):
    """Carrying strap on the top: moulded rubber with a steel core, held by two pressed end caps."""
    rub = mat_plain("strap", (0.007, 0.0068, 0.0066, 1), 0.62, Specular_IOR_Level=0.22)
    n, m = 72, 20
    sec = rrect(21.0, 4.6, 2.0, 0, 0, 5)
    verts = []
    for i in range(n + 1):
        u = i / n * 2 - 1
        q = min(1.0, (1 - abs(u)) / 0.36)
        c = 3.4 + rise * q * q * (3 - 2 * q)
        grip = 1.0 + (0.10 if abs(u) < 0.5 and i % 4 < 2 else 0.0)
        verts += [(cx + u * length / 2, y + c + p[1] * grip, z + p[0]) for p in sec]
    k = len(sec)
    faces = [(i * k + j, i * k + (j + 1) % k, (i + 1) * k + (j + 1) % k, (i + 1) * k + j) for i in range(n) for j in range(k)]
    add_mesh("strap", verts, faces, rub, 50)
    steel = mat_steel("handle_cap", (0.63, 0.615, 0.585, 1), 0.19, 0.3, 0.12)
    screw_m = mat_steel("handle_screw", (0.62, 0.60, 0.57, 1), 0.14, 0.0, 0.15)
    for s in (-1, 1):
        x = cx + s * (length / 2 + 4)
        cap = box_shell("cap", 40, 28, 7, [(1.0, 0), (1.0, 1.4, 0.5), (0, 1.8, 0.4), (-1.6, 8.2, 2.6), (-9, 9.0)], steel)
        cap.rotation_euler = (-math.pi / 2, 0, 0)
        cap.location = (x, y, z)
        sc = screw(4.2, 0.6 + s, screw_m, 1.8, "slot")
        sc.rotation_euler = (-math.pi / 2, 0, 0)
        sc.location = (x + s * 7, y + 8.6, z)


def amp300(dev, prints, lit=False):
    w, h = dev["size"]
    g, pn = dev["grille"], dev["panel"]
    recess = (g["x"] - 4, g["y"] - 4, g["x"] + g["w"] + 4, pn["y"] + pn["h"] + 4)
    cover, (iw, ih, icx, icy) = covered_case(w, h, AMP_DEPTH, recess, prints)
    # grille
    rect = (g["x"], g["y"], g["w"], g["h"])
    gz = -9.0
    gm = mat_grille(os.path.join(prints, "amp300_grille.png"), rect, gz)
    x0, x1 = g["x"], g["x"] + g["w"]
    for k in range(6):
        z = gz - 0.45 * k
        y0, y1 = at(0, g["y"], gz)[1], at(0, g["y"] + g["h"], gz)[1]
        add_mesh("grille", [(x0, y1, z), (x1, y1, z), (x1, y0, z), (x0, y0, z)], [(0, 1, 2, 3)], gm)
    sm = mat_steel("panel_screw", (0.50, 0.49, 0.47, 1), 0.17, 0.0, 0.15)
    for k, x in enumerate((x0 + 9, x0 + 240, x0 + 480, x1 - 240, x1 - 9)):
        for y in (g["y"] + 9, g["y"] + g["h"] - 9):
            if k in (0, 4):
                s = screw(5.0, 0.3 + k + y, sm, 2.0, "hex")
                s.location = at(x, y, gz)
    # control panel
    pz = -4.0
    ink = (0.018, 0.017, 0.016, 1)
    pm = mat_brushed_panel(os.path.join(prints, "amp300.png"), (pn["x"], pn["y"], pn["w"], pn["h"]), pz, ink)
    cx, cy = pn["x"] + pn["w"] / 2, at(0, pn["y"] + pn["h"] / 2, pz)[1]
    box_shell("panel", pn["w"] - 2, pn["h"] / CT - 1, 5, [(0, pz - 9), (0, pz, 1.1), (-4, pz)], pm, cx, cy)
    for x in (pn["x"] + 13, pn["x"] + pn["w"] - 13):
        for y in (pn["y"] + 13, pn["y"] + pn["h"] - 13):
            s = screw(5.4, x * 0.7 + y, sm, 2.2, "hex")
            s.location = at(x, y, pz)
    # covered rail between grille and panel
    ry, rh = at(0, g["y"] + g["h"] + 5.0, -4)[1], 13.5
    loft("rail", [(rrect(iw - 1, rh + 2 * d, 1.2, icx, ry), z) for d, z in fillet([(0, -20), (0, -3.6, 3.2), (-4, -3.6)], 6)], cover)
    # two soft strips between grille and tubes: seen only in the glass, they draw its outline
    if not lit:
        em = Mat("strip")
        em = em.surface(em.n("Emission", {"Color": (0.86, 0.94, 1.0, 1), "Strength": 1.5}).outputs[0])
        tubes = dev["tubes"]
        for x in [tubes[0] - 80] + [t + 80 for t in tubes]:
            ya, yb = at(0, g["y"] + 215, -16)[1], at(0, g["y"] + 40, -16)[1]
            st = add_mesh("strip", [(x - 7, ya, -16), (x + 7, ya, -16), (x + 7, yb, -16), (x - 7, yb, -16)], [(0, 1, 2, 3)], em)
            st.visible_camera = st.visible_diffuse = st.visible_shadow = st.visible_transmission = False
    # tubes stand on a shelf behind the panel
    first = None
    tz = -45.0
    for k, x in enumerate(dev["tubes"]):
        if first is None:
            first = t = tube(lit)
        else:
            t = clone(first)
        t.rotation_euler = (-math.pi / 2, 0, 0)
        t.rotation_euler.rotate_axis("Z", (0.0, 0.12, -0.10, 0.05, -0.14, 0.09)[k])
        t.location = at(x, g["y"] + g["h"] + 4, tz)
        t.scale = (1.1, 1.1, 1.1)
    chassis = mat_plain("chassis", (0.10, 0.098, 0.094, 1), 0.42, 0.8)
    ys = at(0, g["y"] + g["h"] - 6, tz)[1]
    loft("shelf", [(rrect(iw - 6, 12, 1, icx, ys - 6), z) for z in (-79, -14)], chassis, sharp=30)
    return pz


# ----------------------------------------------------------------------------------------------------
# Second batch: faders, Nyzyna Drive, Nyzyna Split, cabinets, microphones
# ----------------------------------------------------------------------------------------------------

def fader_slot(x, y, travel):
    """Moulded guide of a slide control: black strip with a dark slot."""
    strip = mat_phenolic("guide", (0.013, 0.013, 0.0125, 1), 0.32)
    dark = mat_plain("slot_dark", (0.002, 0.002, 0.002, 1), 0.9)
    L = (travel + 16) / CT
    X, Y, _ = at(x, y)
    loops = [(rrect(9.6 + 2 * d, L + 2 * d, 4.8 + d, X, Y), z) for d, z in fillet([(0, 0), (0, 1.3, 0.7), (-2.6, 1.3)], 5)]
    loops += [(rrect(3.4 + 2 * d, L - 8 + 2 * d, 1.7 + d, X, Y), z) for d, z in fillet([(0.8, 1.3), (0, 1.3, 0.35), (0, 0.15)], 4)]
    loft("guide", loops, strip, cap_top=False)
    loft("slot", [(rrect(3.4, L - 8, 1.7, X, Y), z) for z in (0.1, 0.2)], dark)


def fader_cap(size=18, flat=1.0):
    """flat < 1 makes the cap lower than wide (large caps of the equaliser)."""
    k = size / 18.0
    M = Mat("cap")
    o = M.obj()
    x, y, z = M.xyz(o)
    m = M.math("MULTIPLY", M.step(M.math("ABSOLUTE", y), 1.05 * k, 0.8 * k), M.step(z, 4.0 * k, 4.4 * k))
    c = M.col(m, (0.012, 0.0117, 0.0112, 1), lin("#F4EDDD"))
    n = M.bump(M.math("SUBTRACT", 1.0, m), 0.25, M.bump(M.noise(o, 1.4, 3), 0.04))
    mat = M.surface(M.bsdf(Base_Color=c, Roughness=0.30, Normal=n))
    loops = [(rrect(2 * a * k, 2 * b * k, r * k), z * k) for a, b, r, z in
             ((8.6, 7.4, 1.5, 1.6), (8.8, 7.6, 1.7, 2.1), (8.8, 7.6, 1.7, 3.0), (8.3, 6.3, 1.8, 9.0), (8.2, 6.0, 1.9, 10.2), (7.9, 5.6, 1.9, 11.0),
              (7.3, 5.0, 1.7, 11.4), (6.7, 4.2, 1.5, 11.3), (6.2, 3.2, 1.3, 10.9), (5.6, 2.0, 1.0, 10.55), (5.0, 0.8, 0.6, 10.4))]
    ob = loft("cap", loops, mat, sharp=70, cap_bottom=True)
    ob.scale = (1.0, flat, 0.75 if flat < 1 else 1.0)
    return group("fader_cap", [ob])


BUILDERS["lamp_small"] = lambda c: lamp(c["size"])

DRIVE_DEPTH = 56.0


def mat_anodised(colour, ink, prt, rect, z=0.0, rough=0.30, blast=0.055, crown=0.06, resin=(0.030, 0.016, 0.006, 1), brushed=False):
    """Bead-blasted or brushed anodised aluminium. Print: R = lettering, G = thin engraved lines, B = wide resin-filled groove."""
    M = Mat("anodised")
    p = M.pos()
    r, g, b = M.image(prt, M.print_uv(*rect, z=z))[:3]
    x0, y0, w, h = rect
    n = _crown(M, x0 + w / 2, at(0, y0 + h / 2, z)[1], w / 2, h / 2, crown)
    if brushed:
        s = M.noise(M.vec("MULTIPLY", p, (0.012, 2.2, 1.0)), 1.0, 5, 0.75)
        n = M.bump(s, 0.06, n)
    else:
        s = M.noise(p, 1.5, 3, 0.6)
        n = M.bump(s, blast, n)
    cloud = M.step(M.noise(p, 0.006, 2, 0.5), 0.3, 0.75)
    base = M.col(M.math("ADD", M.math("MULTIPLY", s, 0.7), M.math("MULTIPLY", cloud, 0.12)), mix(colour, (0, 0, 0, 1), 0.28), colour)
    base = M.col(M.math("MULTIPLY", g, 0.75), base, (0.50, 0.52, 0.49, 1))              # cutter went through the dye
    any_cut = M.math("MAXIMUM", g, b)
    n1 = M.bump(M.math("SUBTRACT", 1.0, any_cut), 0.55, n)
    n1 = M.bump(r, 0.10, n1)
    metal = M.math("SUBTRACT", 1.0, M.math("MAXIMUM", r, b))
    c = M.col(r, M.col(b, base, resin), ink)
    ro = M.math("ADD", rough, M.math("MULTIPLY", cloud, 0.05))
    ro = M.math("ADD", ro, M.math("MULTIPLY", r, 0.12))
    ro = M.math("SUBTRACT", ro, M.math("MULTIPLY", b, 0.18))
    kw = dict(Anisotropic=0.55, Tangent=M.join(1.0, 0.0, 0.0)) if brushed else {}
    return M.surface(M.bsdf(Base_Color=c, Metallic=metal, Roughness=ro, Normal=n1, Coat_Weight=b, Coat_Roughness=0.08, **kw))


def drive_body(dev, prints):
    w, h = dev["size"]
    D, d0 = DRIVE_DEPTH, 1.0
    fh = (h - D * ST - 2 * d0 * CT) / CT
    cx, cy = w / 2, -(d0 + fh / 2)
    prt = os.path.join(prints, "drive.png")
    green = (0.034, 0.088, 0.066, 1)
    face = mat_anodised(green, lin(CREAM), prt, (0, 0, w, h), crown=0.13, blast=0.07)
    side = mat_anodised(green, lin(CREAM), prt, (9000, 9000, 1, 1), crown=0.0)
    cut = mat_steel("chamfer", (0.20, 0.235, 0.21, 1), 0.34, 0.0, 0.10)
    iw = w - 2 * d0
    c, drop = 3.8, 2.1
    box_shell("side", iw, fh, 24, [(d0, -D + 4), (d0, -D + 4.8, 0.4), (0, -drop)], side, cx, cy, cap=False)
    loft("chamfer", [(rrect(iw - 2 * q, fh - 2 * q, 24 - q, cx, cy), z) for q, z in ((0, -drop), (0.3, -drop + 0.2), (c - 0.3, -0.16), (c, 0))], cut, cap_top=False, sharp=20)
    loft("face", [(rrect(iw - 2 * q, fh - 2 * q, 24 - q, cx, cy), z) for q, z in ((c, 0), (c + 0.3, 0.0))], face)
    gap = mat_plain("gap", (0.006, 0.006, 0.006, 1), 0.9)
    box_shell("gap", iw - 5, fh - 5, 22, [(1, -D), (1, -D + 6)], gap, cx, cy, cap=False)
    base = mat_steel("base", (0.30, 0.31, 0.30, 1), 0.34, 0.0, 0.12)
    box_shell("base", iw, fh, 24, [(d0 - 0.6, -D), (d0 - 0.6, -D + 2.8, 0.8), (-2, -D + 2.8)], base, cx, cy, cap=False)
    sm = mat_steel("body_screw", (0.42, 0.42, 0.41, 1), 0.18, 0.0, 0.12)
    for k, (x, y) in enumerate(((19, 19), (w - 19, 19), (19, h - D * ST - 21), (w - 19, h - D * ST - 21))):
        s = screw(5.6, 0.4 + k * 1.1, sm, 1.6, "hex")
        s.location = at(x, y, 0)
    for side_, x in ((-1, d0 * 0.5), (1, w - d0 * 0.5)):
        for y in (120, 190):
            jack(side_, x, y, -D * 0.5, 14)


RACK_DEPTH = 64.0
RACK_FEET = 8.0


def rack_face(h):
    """Upper and lower edge of the front plate in the picture; above it shows the top of the chassis, below it the feet."""
    return -RACK_DEPTH * ST, h - RACK_FEET * CT


def split_panel(dev, prints):
    """Standing 19 inch unit: brushed graphite front with ears, black steel chassis with vents behind it."""
    w, h = dev["size"]
    y0, y1 = rack_face(h)
    fh = (y1 - y0) / CT
    graphite = (0.060, 0.062, 0.064, 1)
    m = mat_anodised(graphite, lin(CREAM), os.path.join(prints, "split.png"), (0, 0, w, h), rough=0.30, crown=0.09, brushed=True)
    cx, cy = w / 2, -(y0 + y1) / 2 / CT
    box_shell("panel", w, fh, 4, [(0, -5), (0, 0, 1.6), (-4, 0)], m, cx, cy)
    dark = mat_plain("ear_slot", (0.002, 0.002, 0.002, 1), 0.9)
    steel = mat_steel("rack_screw", (0.55, 0.54, 0.52, 1), 0.16, 0.0, 0.14)
    nylon = mat_phenolic("nylon", (0.012, 0.012, 0.012, 1), 0.35)
    for x in (24, w - 24):
        for y in (y0 + 27, y1 - 27):
            X, Y, _ = at(x, y)
            loft("ear", [(rrect(23, 13.5, 6.7, X, Y), z) for z in (0.02, 0.08)], dark)
            ws = washer(10.2, 4, 1.3, nylon)
            ws.location = (X, Y, 0.1)
            s = screw(7.4, x + y, steel, 3.2, "hex")
            s.location = (X, Y, 1.2)
    # chassis: powder-coated steel, a little lower than the plate, with ventilation slots in the lid
    coat = mat_plain("powder", (0.026, 0.0262, 0.0258, 1), 0.8, Specular_IOR_Level=0.02)     # any gloss turns white at this grazing angle
    vent = mat_plain("vent", (0.001, 0.001, 0.001, 1), 1.0, Specular_IOR_Level=0.0)
    top = cy + fh / 2 - 1.2
    ch = fh - 4.0
    box_shell("chassis", w - 84, ch, 2.5, [(-3, -RACK_DEPTH), (0, -RACK_DEPTH, 2), (0, -4)], coat, cx, top - ch / 2, cap=False, cap_bottom=True)
    for gx in (0.24, 0.50, 0.76):
        for i in range(-7, 8):
            X = w * gx + i * 11.0
            add_mesh("vent", [(X - 2.2, top + 0.05, -20), (X + 2.2, top + 0.05, -20), (X + 2.2, top + 0.05, -52), (X - 2.2, top + 0.05, -52)], [(0, 1, 2, 3)], vent)
    rub = mat_plain("rubber", (0.010, 0.010, 0.010, 1), 0.55)
    for x in (w * 0.08, w * 0.92):
        for z in (-16.0, -RACK_DEPTH + 14):
            ft = lathe("foot", [(12.5, -4), (11.5, RACK_FEET - 1, 0), (10.6, RACK_FEET, 0.9), (0, RACK_FEET)], rub, 64)
            ft.rotation_euler = (math.pi / 2, 0, 0)
            ft.location = (x, cy - fh / 2, z)
    bpy.context.scene["floor_y"] = cy - fh / 2 - RACK_FEET
    return m


def capture_head(dev, prints):
    """Nyzyna Capture: covered case like the 300, but one anodised front with a window for the display."""
    w, h = dev["size"]
    d = dev["display"]
    cover, (iw, ih, icx, icy) = covered_case(w, h, AMP_DEPTH, (36, 28, w - 36, h - 40), prints)
    pz = -4.0
    m = mat_anodised((0.024, 0.056, 0.098, 1), lin(CREAM), os.path.join(prints, "capture.png"), (0, 0, w, h), z=pz, crown=0.09, blast=0.06)
    pw, ph = iw - 6, ih - 6
    outer = [(rrect(pw + 2 * q, ph + 2 * q, 6 + q, icx, icy), z) for q, z in fillet([(0, pz - 9), (0, pz, 1.1), (-4, pz)], 9)]
    dw, dh, dcx, dcy = d["w"], d["h"] / CT, d["x"] + d["w"] / 2, at(0, d["y"] + d["h"] / 2, pz)[1]
    hole = [(rrect(dw + 2 * q, dh + 2 * q, 10 + q, dcx, dcy), z) for q, z in fillet([(5, pz), (0, pz, 1.8), (0, pz - 8)], 9)]
    loft("front", outer + hole, m, cap_top=False)
    # matt screen: a mirror here would lie over the text that the program writes on it
    glass = mat_plain("glass", (0.0042, 0.0050, 0.0058, 1), 0.55, Specular_IOR_Level=0.12)
    loft("display", [(rrect(dw + 6, dh + 6, 10, dcx, dcy), z) for z in (pz - 8, pz - 5.5)], glass, sharp=20)
    sm = mat_steel("panel_screw", (0.50, 0.49, 0.47, 1), 0.17, 0.0, 0.15)
    x0, x1, y0, y1 = icx - pw / 2, icx + pw / 2, 28 + 3, h - 40 - 3
    for k, (x, y) in enumerate(((x0 + 14, y0 + 14), (x1 - 14, y0 + 14), (x0 + 14, y1 - 14), (x1 - 14, y1 - 14))):
        s = screw(5.4, 0.5 + 1.3 * k, sm, 2.2, "hex")
        s.location = at(x, y, pz)
    return pz


# ---- cabinets --------------------------------------------------------------------------------------

def speaker(r, style):
    """Bass driver seen from the front, r = outer radius of the basket. style: paper, steel, weave."""
    paint = mat_plain("basket", (0.018, 0.0178, 0.0175, 1), 0.36, 0.2)
    P = []
    fl = lathe("flange", [(r, -6), (r, 1.8, 0.8), (0.925 * r, 1.8, 0.3), (0.92 * r, -3)], paint, 160)
    gas = mat_plain("gasket", (0.030, 0.028, 0.026, 1), 0.75)
    P += [fl, lathe("gasket", [(0.945 * r, 1.0), (0.945 * r, 3.2, 0.6), (0.875 * r, 3.2, 0.6), (0.87 * r, -2)], gas, 160)]
    # surround: two rolls of treated cloth
    sur = Mat("surround")
    o = sur.obj()
    sur = sur.surface(sur.bsdf(Base_Color=(0.016, 0.0155, 0.015, 1), Roughness=0.38, Normal=sur.bump(sur.noise(o, 1.6, 2), 0.05)))
    t = np.linspace(0, 1, 41)
    rr = 0.875 - 0.135 * t
    zz = 0.034 * np.abs(np.sin(t * 2 * math.pi)) ** 0.8 - 0.015 * t
    P.append(lathe("surround", [(a * r, z * r) for a, z in zip(rr, zz)], sur, 160))
    # cone
    C = Mat("cone")
    o = C.obj()
    x, y, z = C.xyz(o)
    rad = C.math("SQRT", C.math("ADD", C.math("MULTIPLY", x, x), C.math("MULTIPLY", y, y)))
    ang = C.math("ARCTAN2", y, x)
    if style == "weave":
        k = 2 * math.pi / (0.030 * r)
        s = C.math("MULTIPLY", C.math("SINE", C.math("MULTIPLY", x, k)), C.math("SINE", C.math("MULTIPLY", y, k)))
        col = C.col(C.step(s, -0.5, 0.5), (0.070, 0.105, 0.060, 1), (0.150, 0.215, 0.120, 1))
        cone = C.surface(C.bsdf(Base_Color=col, Roughness=0.42, Normal=C.bump(s, 0.10), Coat_Weight=0.4, Coat_Roughness=0.2))
    else:
        fib = C.noise(C.join(C.math("MULTIPLY", ang, 26.0), C.math("MULTIPLY", rad, 0.09), 0.0), 1.0, 5, 0.7)
        c0 = (0.040, 0.0385, 0.036, 1) if style == "paper" else (0.052, 0.050, 0.047, 1)
        col = C.col(C.step(fib, 0.25, 0.75), mix(c0, (0, 0, 0, 1), 0.35), mix(c0, (1, 1, 1, 1), 0.035))
        cone = C.surface(C.bsdf(Base_Color=col, Roughness=0.62, Normal=C.bump(fib, 0.16)))
    t = np.linspace(0, 1, 60)
    cr = 0.742 + (0.27 - 0.742) * t
    cz = -0.012 - 0.30 * t ** 0.86
    if style != "weave":
        for c in (0.16, 0.32, 0.48, 0.64):                  # pressed stiffening rings
            cz = cz + 0.010 * np.exp(-((t - c) / 0.018) ** 2)
    P.append(lathe("cone", [(a * r, z * r) for a, z in zip(cr, cz)], cone, 200))
    q = {"paper": (0.030, 0.0295, 0.028, 1), "steel": (0.62, 0.61, 0.59, 1), "weave": (0.014, 0.014, 0.0135, 1)}[style]
    if style == "steel":
        cap = mat_spun("dustcap", q, 0.30, 0.5, 0.02)
    else:
        K = Mat("dustcap")
        cap = K.surface(K.bsdf(Base_Color=q, Roughness=0.7 if style == "paper" else 0.24, Normal=K.bump(K.noise(K.obj(), 1.4, 4, 0.7), 0.10 if style == "paper" else 0.01)))
    t = np.linspace(0, 1, 24)
    P.append(lathe("dustcap", [(0.31 * r, -0.285 * r)] + [(0.30 * r * math.cos(a), (-0.283 + 0.125 * math.sin(a)) * r) for a in t[:-1] * math.pi / 2] + [(0, -0.158 * r)], cap, 128))
    glue = mat_plain("glue", (0.010, 0.010, 0.0098, 1), 0.22)
    P.append(lathe("glue", [(0.335 * r, -0.272 * r), (0.325 * r, -0.262 * r, 0.6), (0.300 * r, -0.268 * r)], glue, 128))
    sc = mat_steel("speaker_screw", (0.40, 0.39, 0.37, 1), 0.2, 0.0, 0.15)
    n = 8
    for i in range(n):
        a = 2 * math.pi * (i + 0.5) / n
        s = screw(max(0.030 * r, 1.9), i * 1.7, sc, max(0.016 * r, 1.0), "hex")
        s.location = (0.965 * r * math.cos(a), 0.965 * r * math.sin(a), 1.7)
        P.append(s)
    return group("speaker", P)


def horn(w, h, mat):
    """Tweeter horn: flange with a deep rounded throat."""
    loops = [(rrect(w * a, h * b, 7 * c + 0.6), z) for a, b, c, z in
             ((1.0, 1.0, 1.0, -3), (1.0, 1.0, 1.0, 1.2), (0.99, 0.985, 1.0, 1.8), (0.90, 0.86, 1.0, 1.8), (0.88, 0.83, 1.0, 1.0), (0.80, 0.66, 1.0, -8),
              (0.62, 0.42, 0.9, -18), (0.40, 0.26, 0.7, -27), (0.22, 0.18, 0.5, -34))]
    H = loft("horn", loops, mat, sharp=60)
    H.data.materials.append(mat_plain("throat", (0.001, 0.001, 0.001, 1), 1.0))
    H.data.polygons[-1].material_index = 1
    return group("horn", [H])


def cabinet(dev, prints):
    w, h = dev["size"]
    cover, (iw, ih, icx, icy) = covered_case(w, h, dev["depth"], dev["recess"], prints, inner=15.0, floor=70.0, corner=dev.get("cornerScale", 1.0),
                                             rivets=((13.5, 16), (50, 16), (13.5, 50)), rivets_top=((13.5, 24), (13.5, 52)), handle=dev.get("handle", False))
    bz = -13.0
    B = Mat("baffle")
    p = B.pos()
    n = B.bump(B.noise(p, 0.9, 4, 0.7), 0.22)
    board = B.bsdf(Base_Color=(0.0085, 0.0083, 0.0080, 1), Specular_IOR_Level=0.3, Roughness=B.math("ADD", 0.45, B.math("MULTIPLY", B.noise(p, 0.04, 3), 0.2)), Normal=n)
    # openings of the board, cut in the shader: discs for drivers and ports, a box for the horn
    hole = 0.0
    discs = [(s["x"], s["y"], s["r"] * 0.955) for s in dev["speakers"]] + [(q["x"], q["y"], q["r"] * 0.9) for q in dev.get("ports", [])]
    tw = dev.get("tweeter")
    if tw and "r" in tw:
        discs.append((tw["x"], tw["y"], tw["r"] * 0.9))
    for x, y, r in discs:
        hole = B.math("MAXIMUM", hole, B.math("LESS_THAN", B.vec("DISTANCE", B.vec("MULTIPLY", p, (1, 1, 0)), at(x, y, bz)[:2] + (0.0,)), r))
    if tw and "w" in tw:
        q = B.xyz(B.vec("ABSOLUTE", B.vec("SUBTRACT", p, at(tw["x"], tw["y"], bz))))
        hole = B.math("MAXIMUM", hole, B.math("MULTIPLY", B.math("LESS_THAN", q[0], tw["w"] * 0.47), B.math("LESS_THAN", q[1], tw["h"] / CT * 0.46)))
    baf = B.surface(B.n("MixShader", {0: hole, 1: board, 2: B.n("BsdfTransparent").outputs[0]}).outputs[0])
    add_mesh("baffle", [(icx - iw / 2, icy - ih / 2, bz), (icx + iw / 2, icy - ih / 2, bz), (icx + iw / 2, icy + ih / 2, bz), (icx - iw / 2, icy + ih / 2, bz)], [(0, 1, 2, 3)], baf)
    first = None
    for k, s in enumerate(dev["speakers"]):
        if first is None:
            g = first = speaker(s["r"], dev["cone"])
        else:
            g = clone(first)
        g.location = at(s["x"], s["y"], bz + 0.2)
        g.rotation_euler = (0, 0, 0.13 * k)
    black = mat_phenolic("horn_plastic", (0.012, 0.012, 0.0118, 1), 0.36)
    sc = mat_steel("horn_screw", (0.40, 0.39, 0.37, 1), 0.2, 0.0, 0.15)
    if tw:
        if "r" in tw:
            r = tw["r"]
            tube_ = lathe("ring", [(r, -2), (r, 1.6, 0.8), (0.86 * r, 1.6, 0.4), (0.62 * r, -6, 3), (0.42 * r, -8)], black, 96)
            bul = lathe("bullet", [(0.40 * r, -9), (0.36 * r, -3, 1.5), (0.15 * r, 1.0, 1.0), (0, 1.8)], mat_steel("bullet", (0.70, 0.69, 0.66, 1), 0.08, 0.0, 0.05), 64)
            back = lathe("back", [(0.62 * r, -7.6), (0, -7.6)], mat_plain("throat", (0.002, 0.002, 0.002, 1), 1), 48)
            g = group("tweeter", [tube_, bul, back])
            for o in g.children:
                o.location.z += 9
            g.location = at(tw["x"], tw["y"], bz)
        else:
            g = horn(tw["w"], tw["h"] / CT, black)
            g.location = at(tw["x"], tw["y"], bz + 0.4)
            for sx in (-1, 1):
                for sy in (-1, 1):
                    q = screw(2.8, sx + 2 * sy, sc, 1.5, "hex")
                    q.location = at(tw["x"] + sx * tw["w"] * 0.465, tw["y"] + sy * tw["h"] * 0.44, bz + 2.0)
    for pt in dev.get("ports", []):
        r = pt["r"]
        ring = lathe("port", [(r, 0), (r, 1.6, 0.8), (0.90 * r, 1.8, 0.6), (0.80 * r, -5, 6), (0.78 * r, -60)], black, 128)
        ring.location = at(pt["x"], pt["y"], bz + 0.1)
        end = lathe("port_end", [(0.80 * r, -26), (0, -26)], mat_plain("throat", (0.001, 0.001, 0.001, 1), 1.0, Specular_IOR_Level=0.0), 64)
        end.location = ring.location
    return bz


def clone(src):
    e = bpy.data.objects.new(src.name, None)
    bpy.context.scene.collection.objects.link(e)
    for ch in src.children:
        if ch.type == "EMPTY":
            d = clone(ch)
            d.location, d.rotation_euler, d.scale = ch.location, ch.rotation_euler, ch.scale
        else:
            d = ch.copy()
            bpy.context.scene.collection.objects.link(d)
        d.parent = e
    return e


# ---- microphones -----------------------------------------------------------------------------------
# Upright, head on top, seen from the front. z = 0 is the middle of the capsule. Generic original shapes.

def mat_mesh(name, radius, pitch=1.7, wire=(0.50, 0.49, 0.47, 1), back=(0.004, 0.004, 0.004, 1), rough=0.3):
    """Woven wire grille, 45 degrees, wrapped around a body of the given radius."""
    M = Mat(name)
    x, y, z = M.xyz(M.obj())
    u = M.math("MULTIPLY", M.math("ARCSINE", M.math("MAXIMUM", M.math("MINIMUM", M.math("DIVIDE", x, radius * 1.02), 0.999), -0.999)), radius)
    # flat tops: the wrapped mapping would stretch the wires, there the cloth lies in the plane of the lid
    lid = M.math("GREATER_THAN", M.xyz(M.normal())[1], 0.80)             # microphones stand along +Y
    pick = lambda a, b: M.math("ADD", M.math("MULTIPLY", a, M.math("SUBTRACT", 1.0, lid)), M.math("MULTIPLY", b, lid))
    u, v = pick(u, x), pick(z, y)
    masks = []
    for s in (1.0, -1.0):
        a = M.math("DIVIDE", M.math("ADD", u, M.math("MULTIPLY", v, s)), pitch * 1.414)
        t = M.math("ABSOLUTE", M.math("SUBTRACT", M.math("FRACT", M.math("ADD", a, 1000.0)), 0.5))
        masks.append(M.step(t, 0.24, 0.40))
    w = M.math("MAXIMUM", masks[0], masks[1])
    n = M.bump(M.math("ADD", M.math("MULTIPLY", masks[0], 0.6), M.math("MULTIPLY", masks[1], 0.4)), 0.35)
    return M.surface(M.bsdf(Base_Color=M.col(w, back, wire), Metallic=w, Roughness=M.math("SUBTRACT", 0.75, M.math("MULTIPLY", w, 0.75 - rough)), Normal=n))


def mat_slots(name, base, metallic, rough, count, z0, z1, duty=0.45, horizontal=0.0):
    """Painted or plated body with a ring of long vertical slots (or horizontal ones, by pitch) between z0 and z1."""
    M = Mat(name)
    o = M.obj()
    x, y, z = M.xyz(o)
    if horizontal:
        f = M.math("DIVIDE", M.math("ADD", z, 1000.0 * horizontal), horizontal)
        lim = M.math("MULTIPLY", M.step(M.math("ABSOLUTE", x), count + 0.3, count - 0.3), M.math("MULTIPLY", M.math("GREATER_THAN", z, z0), M.math("LESS_THAN", z, z1)))
    else:
        f = M.math("ADD", M.math("DIVIDE", M.math("MULTIPLY", M.math("ARCTAN2", x, M.math("MULTIPLY", y, -1.0)), count), 2 * math.pi), 100.5)
        lim = M.math("MULTIPLY", M.step(z, z0, z0 + 0.6), M.step(z, z1, z1 - 0.6))
    t = M.math("MULTIPLY", M.math("ABSOLUTE", M.math("SUBTRACT", M.math("FRACT", f), 0.5)), 2.0)
    m = M.math("MULTIPLY", M.step(t, duty + 0.06, duty - 0.06), lim)
    n = M.bump(M.math("SUBTRACT", 1.0, m), 0.8, M.bump(M.noise(o, 1.2, 3), 0.02))
    c = M.col(m, base, (0.002, 0.002, 0.002, 1))
    met = M.math("MULTIPLY", M.math("SUBTRACT", 1.0, m), metallic)
    return M.surface(M.bsdf(Base_Color=c, Metallic=met, Roughness=M.math("ADD", rough, M.math("MULTIPLY", m, 0.4)), Normal=n))


def mat_paint(name, colour, rough=0.38, tex=0.05):
    """Fine structure paint of microphone bodies."""
    M = Mat(name)
    o = M.obj()
    r = M.math("ADD", rough, M.math("MULTIPLY", M.noise(o, 0.08, 4, 0.6), 0.14))
    return M.surface(M.bsdf(Base_Color=colour, Roughness=r, Normal=M.bump(M.noise(o, 1.7, 3, 0.7), tex)))


def _xlr(z, r, mat):
    dark = mat_plain("socket_in", (0.004, 0.004, 0.004, 1), 0.7)
    return [lathe("xlr", [(r * 0.9, z), (r, z - 1.0, 0.4), (r, z - 13, 0.8), (r * 0.84, z - 14, 0.4), (r * 0.80, z - 10)], mat, 96),
            lathe("xlr_in", [(r * 0.82, z - 11.5), (0, z - 11.5)], dark, 48)]


def microphone(kind):
    nickel = mat_steel("mic_nickel", (0.60, 0.585, 0.56, 1), 0.24, 0.0, 0.08)
    chrome = mat_steel("mic_chrome", (0.70, 0.69, 0.67, 1), 0.10, 0.0, 0.06)
    black = mat_paint("mic_black", (0.0095, 0.0094, 0.0092, 1), 0.33)
    grey = mat_paint("mic_grey", (0.036, 0.037, 0.0365, 1), 0.36)
    L = lambda name, p, m, **k: lathe(name, p, m, k.pop("segs", 192), **k)
    if kind == "stage_dyn":
        P = [L("head", [(13.0, -17), (13.4, -16, 0.5), (13.4, 9.5, 0.6), (12.6, 11)], mat_slots("h", (0.020, 0.020, 0.0195, 1), 0.0, 0.34, 26, -12.5, 7.5, 0.5)),
             L("mesh", [(12.5, 10), (12.2, 13.2, 1.6), (0, 14.4)], mat_mesh("m", 13, 1.5)), L("rim", [(13.4, 8.6), (13.7, 9.2, 0.3), (13.7, 11, 0.4), (12.3, 11.6)], chrome),
             L("ring", [(12.6, -16.6), (12.9, -17.2, 0.3), (12.9, -20.4, 0.3), (12.2, -21)], nickel),
             L("body", [(12.0, -20.5), (12.4, -22, 0.8), (11.6, -48, 30), (8.9, -78, 30), (8.7, -101, 0.6), (8.0, -102)], grey)] + _xlr(-101, 8.4, nickel)
    elif kind == "kick_round":
        P = [L("mesh", [(26.8 * math.cos(a) ** 0.92, -3 + 28.4 * math.sin(a)) for a in np.linspace(0, math.pi / 2, 40)[:-1]] + [(0, 25.4)], mat_mesh("m", 27, 2.1)),
             L("ring", [(26.6, -3), (27.9, -3.4, 0.6), (27.9, -7.6, 0.6), (26.8, -8)], chrome),
             L("body", [(26.8, -7), (27.0, -10, 2), (25.6, -26, 14), (17.0, -44, 14), (13.4, -58, 10), (12.6, -84, 1.2), (9, -86)], mat_paint("silver", (0.23, 0.225, 0.215, 1), 0.34), n=12),
             L("groove", [(12.95, -70), (12.9, -72.4)], black)] + _xlr(-85, 9.2, nickel)
    elif kind == "kick_scoop":
        def scoops(th, r, z):
            c = np.clip(np.cos(th * 8) * 1.4, 0, 1)
            return r - (4.2 * c ** 1.5 * np.clip((-16 - z) / 6, 0, 1) * np.clip((z + 56) / 8, 0, 1) if r > 12 else 0)
        P = [L("mesh", [(24.4, 6), (24.0, 14.0, 5), (0, 16.4)], mat_mesh("m", 25, 2.3, (0.36, 0.355, 0.345, 1))),
             L("rim", [(24.6, 7.0), (26.2, 6.4, 0.8), (26.2, 2.4, 0.6), (25.2, 1.6)], nickel),
             L("body", [(25.0, 2.4), (25.4, 0.5, 0.8), (25.4, -58, 5), (14.0, -66, 5), (11.0, -72, 4), (10.6, -88, 0.8), (8.6, -89)], black, segs=384, mod=scoops, n=10)] + _xlr(-88, 9.0, nickel)
    elif kind == "broadcast_dyn":
        shell = (0.21, 0.200, 0.180, 1)
        P = [L("mesh", [(16.2, -20), (16.2, 13, 6), (9, 20.4, 7), (0, 21.2)], mat_mesh("m", 16.5, 1.6, (0.44, 0.425, 0.395, 1)), n=12),
             L("band", [(16.4, -19), (17.1, -19.6, 0.4), (17.1, -25.4, 0.4), (16.6, -26)], nickel),
             L("body", [(16.6, -25), (16.8, -26.4, 0.6), (16.8, -100, 3.5), (11, -104, 2), (9.2, -106)], mat_slots("b", shell, 0.15, 0.40, 14, -92, -33, 0.30)),
             L("band2", [(17.0, -61.0), (17.4, -61.4, 0.3), (17.4, -65, 0.3), (17.0, -65.4)], nickel)] + _xlr(-104, 9.4, nickel)
    elif kind == "studio_dyn":
        def body(z0, z1, grow, m, name, tap=0.0, e=1.6, n=7):
            pr = fillet([(-6, z0), (0, z0, e), (-tap, z1, e), (-6 - tap, z1)], n)
            return loft(name, [(rrect(39 + 2 * (d + grow), 28 + 2 * (d + grow), 11 + d + grow), z) for d, z in pr], m, cap_bottom=True)
        P = [body(-22, 19, -0.8, mat_mesh("m", 19.5, 1.9, (0.34, 0.335, 0.325, 1)), "mesh", 1.0, 7), body(-26, -21, 0.4, chrome, "band", 0, 0.8),
             body(-72, -26, 0.0, black, "body", 0, 2.2),
             L("neck", [(12.5, -71), (12.5, -80, 1.0), (13.2, -81, 0.4), (13.2, -92, 0.6), (10, -93)], grey, mod=lambda th, r, z: r - (0.5 * (np.cos(th * 40) > 0) if z < -81.5 and r > 12.9 else 0), segs=320)] + _xlr(-92, 9.0, nickel)
        for x in (-19.2, 19.2):
            P.append(L("pivot", [(3.4, -1), (3.4, 1.6, 0.5), (0, 1.9)], nickel, segs=48))
            P[-1].rotation_euler = (0, math.copysign(math.pi / 2, x), 0)
            P[-1].location = (x, 0, -48)
    elif kind == "ribbon_8":
        win = mat_slots("w", (0.52, 0.505, 0.475, 1), 1.0, 0.26, 10.5, -25.5, 25.5, 0.52, horizontal=3.0)
        pr = fillet([(-7, 35), (0, 35, 5.5), (0, -35, 5.5), (-7, -35)], 9)[::-1]
        P = [loft("case", [(rrect(33 + 2 * d, 24 + 2 * d, 10 + d), z) for d, z in pr], win, cap_bottom=True),
             L("frame", [(9.6, -34), (9.6, -39, 1.0), (7.6, -41, 0.8), (7.6, -92, 0.8), (7, -93)], black),
             L("ring", [(7.6, -45), (8.4, -45.6, 0.4), (8.4, -49, 0.4), (7.6, -49.6)], nickel)] + _xlr(-92, 8.2, nickel)
    elif kind == "fet_large":
        P = [L("mesh", [(22.6, -15), (22.6, 13, 2.2), (20.6, 15)], mat_mesh("m", 23, 1.9, (0.58, 0.565, 0.54, 1))),
             L("lid", [(22.4, 13.2), (23.0, 13.6, 0.5), (23.0, 17.0, 1.6), (16, 19.8, 6), (0, 20.6)], nickel),
             L("band", [(22.8, -14), (23.4, -14.6, 0.5), (23.4, -19.4, 0.5), (22.8, -20)], chrome),
             L("body", [(22.8, -19), (23.0, -20.4, 0.6), (23.0, -92, 2.4), (15.0, -100, 3), (10, -101)], mat_spun("satin", (0.50, 0.485, 0.455, 1), 0.33, 0.0, 0.0), n=10),
             L("line", [(23.12, -84), (23.12, -85.2)], black)] + _xlr(-100, 9.6, nickel)
    elif kind == "hyper_dyn":
        P = [L("mesh", [(14.0, -11), (15.6, 6, 6), (14.6, 14, 4), (0, 16.6)], mat_mesh("m", 15.5, 1.5, (0.30, 0.295, 0.285, 1)), n=10),
             L("ring", [(14.0, -10.4), (14.8, -11, 0.4), (14.8, -13.6, 0.4), (13.4, -14.4)], chrome),
             L("body", [(13.4, -14), (13.4, -16, 1), (10.4, -30, 12), (9.4, -60, 40), (9.2, -106, 0.8), (8.4, -107)], black, n=10),
             L("line", [(9.75, -40), (9.7, -42.2)], nickel)] + _xlr(-106, 8.8, nickel)
    elif kind == "small_cond":
        satin = mat_spun("satin", (0.52, 0.505, 0.475, 1), 0.30, 0.0, 0.0)
        P = [L("mesh", [(7.4, 5.5), (7.2, 7.6, 1.0), (0, 8.2)], mat_mesh("m", 8, 1.2)),
             L("capsule", [(7.6, -14), (8.3, -13.4, 0.4), (8.3, 5.4, 0.6), (7.5, 6.6)], mat_slots("c", (0.52, 0.505, 0.475, 1), 1.0, 0.26, 18, -8.5, 1.5, 0.5)),
             L("gap", [(7.7, -13), (7.7, -15.4)], black),
             L("body", [(7.8, -14.6), (8.5, -15.2, 0.4), (8.5, -96, 0.8), (7.6, -97)], satin),
             L("line", [(8.56, -26), (8.56, -27.2)], black)] + _xlr(-96, 8.0, nickel)
        P.append(add_mesh("switch", [(-1.6, -8.62, -40), (1.6, -8.62, -40), (1.6, -8.62, -33), (-1.6, -8.62, -33)], [(0, 1, 2, 3)], black))
    elif kind == "ribbon_hyper":
        t = np.linspace(-0.40 * math.pi, math.pi / 2, 28)
        P = [L("mesh", [(15.0 * math.cos(a) if a < math.pi / 2 - 1e-6 else 0, 15.0 * math.sin(a)) for a in t], mat_mesh("m", 15.2, 1.7, (0.42, 0.41, 0.39, 1))),
             L("belt", [(14.8, -1.6), (15.7, -1.2, 0.4), (15.7, 1.2, 0.4), (14.8, 1.6)], nickel),
             L("collar", [(5, -13), (9.2, -14, 1.0), (9.6, -21, 0.5), (9.0, -22)], nickel),
             L("body", [(9.0, -21.4), (9.2, -22.4, 0.4), (9.2, -104, 0.8), (8, -105)], black),
             L("line", [(9.28, -30), (9.28, -32.4)], mat_plain("white", lin("#E9E4D6"), 0.5))] + _xlr(-104, 8.7, nickel)
    else:
        raise KeyError(kind)
    g = group("mic", P)
    g.rotation_euler = (-math.pi / 2, 0, 0)
    return g


MICS = ("stage_dyn", "kick_round", "kick_scoop", "broadcast_dyn", "studio_dyn", "ribbon_8", "fet_large", "hyper_dyn", "small_cond", "ribbon_hyper")
