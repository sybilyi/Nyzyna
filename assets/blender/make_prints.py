"""Silk-screen prints and engraving masks (system Python: numpy, Pillow, fontTools).

One picture per device in build/ui/prints: R = lettering and scales, G = contour lines, B = scratches.
Usage: python make_prints.py [device ...]
"""
import math
import os
import sys

import numpy as np
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer
from PIL import Image, ImageDraw, ImageFont
from scipy.ndimage import distance_transform_edt, gaussian_filter, label

import nyzlib as nz

FONTS = os.path.join(nz.ASSETS, "fonts")
PPU = 8


def font_file(family, weight):
    """Static instance of a variable font, cached in build/ui/fonts."""
    out = os.path.join(nz.BUILD, "fonts", "%s-%d.ttf" % (family, weight))
    if not os.path.exists(out):
        os.makedirs(os.path.dirname(out), exist_ok=True)
        f = TTFont(os.path.join(FONTS, family + ".ttf"))
        instancer.instantiateVariableFont(f, {"wght": weight}, inplace=True)
        f.save(out)
    return out


class Sheet:
    """Drawing surface in layout units."""

    def __init__(self, x0, y0, w, h, ppu=PPU):
        self.x0, self.y0, self.w, self.h, self.ppu = x0, y0, w, h, ppu
        self.size = (int(round(w * ppu)), int(round(h * ppu)))
        self.ink = Image.new("L", self.size, 0)
        self.d = ImageDraw.Draw(self.ink)
        self.boxes = []                                    # layout rectangles that contour lines must leave free
        ys, xs = np.mgrid[0:self.size[1], 0:self.size[0]].astype(np.float32)
        self.X, self.Y = (xs + 0.5) / ppu + x0, (ys + 0.5) / ppu + y0
        self.clear = np.full(self.X.shape, 1e3, np.float32)
        self.wear = np.zeros(self.X.shape, np.float32)

    def text(self, s, x, y, size, family="SofiaSansSemiCondensed", weight=650, track=0.05, align="c", free=1.8):
        """Text centred vertically on its capital height at y."""
        f = ImageFont.truetype(font_file(family, weight), size * self.ppu, layout_engine=ImageFont.Layout.BASIC)
        adv, pos = 0.0, []
        for i, ch in enumerate(s):
            pos.append(adv)
            nxt = s[i + 1] if i + 1 < len(s) else ""
            adv += (f.getlength(ch + nxt) - f.getlength(nxt) if nxt else f.getlength(ch)) + (track * size * self.ppu if nxt else 0)
        cap = -f.getbbox("H", anchor="ls")[1]
        px = (x - self.x0) * self.ppu - {"c": adv / 2, "l": 0, "r": adv}[align]
        py = (y - self.y0) * self.ppu + cap / 2
        for ch, p in zip(s, pos):
            self.d.text((px + p, py), ch, font=f, fill=255, anchor="ls")
        w, h = adv / self.ppu, cap / self.ppu
        lx = x - {"c": w / 2, "l": 0, "r": w}[align]
        self.keep_box(lx - free - 1, y - h / 2 - free, w + 2 * free + 2, h + 2 * free)
        return w

    def keep_box(self, x, y, w, h, r=3.0):
        self.clear = np.minimum(self.clear, nz.rounded_box_sdf(self.X, self.Y, x + w / 2, y + h / 2, w / 2, h / 2, r))

    def keep_disc(self, x, y, r):
        self.clear = np.minimum(self.clear, np.hypot(self.X - x, self.Y - y) - r)

    def add(self, mask):
        a = np.asarray(self.ink, np.float32) / 255
        self.ink = Image.fromarray((np.maximum(a, mask) * 255 + 0.5).astype(np.uint8))
        self.d = ImageDraw.Draw(self.ink)

    def scale_ring(self, x, y, r, n=11, line=0.85, tick=3.0, sweep=135.0):
        """Value ring: open circle, ticks pointing inwards as on a map depression."""
        dx, dy = self.X - x, self.Y - y
        rad = np.hypot(dx, dy)
        ang = np.degrees(np.arctan2(dx, -dy))
        aa = lambda d: np.clip(0.5 - d * self.ppu, 0, 1)
        m = aa(np.maximum(np.abs(rad - r) - line / 2, (np.abs(ang) - sweep) * math.pi / 180 * r - line / 2))
        for i in range(n):
            a = math.radians(-sweep + 2 * sweep * i / (n - 1))
            ux, uy = math.sin(a), -math.cos(a)
            t = dx * ux + dy * uy
            o = np.abs(-dx * uy + dy * ux)
            big = i in (0, n // 2, n - 1)
            lw, ln = (1.25, tick + 0.6) if big else (0.85, tick)
            m = np.maximum(m, aa(np.maximum(o - lw / 2, np.maximum(t - r, (r - ln) - t))))
        self.add(m)
        self.keep_disc(x, y, r + 1.9)

    def save(self, name, contour=None):
        os.makedirs(nz.PRINTS, exist_ok=True)
        g = np.zeros(self.X.shape, np.float32) if contour is None else contour
        rgb = np.dstack([np.asarray(self.ink), (g * 255 + 0.5).astype(np.uint8), (self.wear * 255).astype(np.uint8)])
        path = os.path.join(nz.PRINTS, name + ".png")
        Image.fromarray(rgb).save(path, compress_level=3)
        print("print", path, rgb.shape)


def drop_fragments(mask, width, ppu, shortest):
    """Remove pieces of contour lines shorter than `shortest` units."""
    lab, n = label(mask > 0.5, structure=np.ones((3, 3)))
    if n == 0:
        return mask
    length = np.bincount(lab.ravel(), minlength=n + 1) / (width * ppu * ppu)
    ok = length >= shortest
    ok[0] = False
    keep = ok[lab]
    grown = keep | np.roll(keep, 1, 0) | np.roll(keep, -1, 0) | np.roll(keep, 1, 1) | np.roll(keep, -1, 1)
    print("  contour lines kept %d, fragments dropped %d" % (ok.sum(), n - ok.sum()))
    return np.where(grown & ((lab == 0) | keep), mask, 0)


# ---- contour motifs: what the pedal does to the sound, as a map --------------------------------------

def motif_press(S, dev, width):
    """Compressor: wave lines that are pressed flat and close together towards the middle."""
    w, h = dev["size"]
    yc = 157.0
    v = (S.Y - yc) / 130.0
    a = np.abs(v)
    t = S.X / w * 2 * math.pi
    swell = np.sin(1.1 * t + 0.6 + 2.2 * v) + 0.40 * np.sin(2.3 * t + 2.1 - 3.0 * v)
    n = nz.smooth_noise(S.X.shape, 48 * S.ppu, 5, 2)
    y2 = v + (0.085 * swell + 0.11 * n) * np.clip(a * 1.5, 0, 1) ** 1.3
    f = np.sign(y2) * ((np.abs(y2) + 0.05) ** 0.55 - 0.05 ** 0.55) * 25.0
    return nz.line_mask(f, S.ppu, width, offset=0.5)


def motif_hills(S, dev, width):
    """Overdrive: rounded hills with their tops cut flat. The knobs and the switch stand on the plateaus."""
    tops = [(c["x"], c["y"], 25.0) for c in dev["controls"] if c["type"] == "knob"]
    foot = [c for c in dev["controls"] if c["type"] == "foot"][0]
    tops.append((foot["x"] + 6, foot["y"] - 2, 27.0))
    f = np.zeros(S.X.shape, np.float32)
    warp = nz.smooth_noise(S.X.shape, 40 * S.ppu, 11, 2) * 13
    warp2 = nz.smooth_noise(S.X.shape, 40 * S.ppu, 12, 2) * 13
    for i, (x, y, s) in enumerate(tops):
        d2 = (S.X + warp - x) ** 2 + ((S.Y + warp2 - y) * 0.96) ** 2
        f += 1.35 * np.exp(-d2 / (2 * s * s))
    f += 0.10 * nz.smooth_noise(S.X.shape, 55 * S.ppu, 13, 2)
    f = np.minimum(f, 0.93)                                # clipping, literally
    return nz.line_mask(f, S.ppu, width, step=0.085, offset=0.03)


def motif_fan(S, dev, width):
    """Auto Wah: a filter that opens. Lines fan out of the lower left corner."""
    w, h = dev["size"]
    x, y = S.X + 34, (h + 26) - S.Y
    a = np.arctan2(y, x)
    r = np.hypot(x, y)
    n = nz.smooth_noise(S.X.shape, 70 * S.ppu, 31, 2)
    a = a + 0.055 * np.sin(r / 30.0) * np.clip(r / 220, 0, 1) + 0.05 * n
    return nz.line_mask(a, S.ppu, width, step=math.pi / 2 / 34, offset=0.012)


def motif_terraces(S, dev, width):
    """Digital Wah: eight terraces, one per step of the sequence."""
    xs = [c["x"] for c in dev["controls"] if c["type"] == "fader"]
    pitch = xs[1] - xs[0]
    f = np.zeros(S.X.shape, np.float32)
    n1 = nz.smooth_noise(S.X.shape, 46 * S.ppu, 41, 2)
    low = np.clip((S.Y - 150) / 40, 0, 1)
    for i, x in enumerate(xs[:-1]):
        e = x + pitch / 2 + low * (9.0 * np.sin(S.Y / 27.0 + i * 0.7) + 7.0 * n1) + 0.8 * np.sin(S.Y / 9.0 + i)
        f += 1.0 / (1.0 + np.exp(-(S.X - e) / (1.5 + 1.6 * low)))
    return nz.line_mask(f, S.ppu, width, step=1.0 / 3.0, offset=1.0 / 6.0)


def motif_octaves(S, dev, width):
    """Octaver: the same wave with one, two and four periods."""
    w, h = dev["size"]
    t = (S.X / w - 0.5) * 2 * math.pi
    y = S.Y
    s = lambda a, b: np.clip((y - a) / (b - a), 0, 1) ** 2 * (3 - 2 * np.clip((y - a) / (b - a), 0, 1))
    k1 = s(105, 150)
    k2 = s(195, 235)
    wave = np.cos(t) * 13 * (1 - k1) + np.cos(2 * t + 0.5) * 9.5 * k1 * (1 - k2) + np.cos(4 * t) * 5.2 * k2
    return nz.line_mask(y + wave, S.ppu, width, step=7.0, offset=3.0)


def motif_torn(S, dev, width):
    """Fuzz: torn, jagged loops."""
    rng = np.random.default_rng(77)

    def jag(cell, seed):
        r = np.random.default_rng(seed)
        gh, gw = int(S.h / cell) + 4, int(S.w / cell) + 4
        g = r.uniform(-1, 1, (gh, gw))
        yy, xx = (S.Y - S.y0) / cell, (S.X - S.x0) / cell
        yi, xi = yy.astype(int), xx.astype(int)
        fy, fx = yy - yi, xx - xi
        # triangles instead of squares: straight edges and hard corners
        a, b, c, d = g[yi, xi], g[yi, xi + 1], g[yi + 1, xi], g[yi + 1, xi + 1]
        return np.where(fx + fy < 1, a + (b - a) * fx + (c - a) * fy, d + (c - d) * (1 - fx) + (b - d) * (1 - fy))
    f = np.hypot((S.X - 82) * 1.25, (S.Y - 150)) / 9.0
    f = f + 1.15 * jag(24, 1) + 0.55 * jag(9, 2) + 0.15 * jag(4.2, 3)
    return nz.line_mask(f.astype(np.float32), S.ppu, width, step=1.0, offset=0.4)


def motif_drift(S, dev, width):
    """Chorus: two copies of one wave that drift apart and meet again."""
    w, h = dev["size"]
    t = S.X / w * 2 * math.pi
    n = nz.smooth_noise(S.X.shape, 90 * S.ppu, 51, 1)
    base = S.Y + 15 * np.sin(0.9 * t + S.Y / 90 + 0.4) + 9 * n
    drift = 3.4 + 2.5 * np.sin(1.25 * t + S.Y / 41.0)
    a = nz.line_mask(base, S.ppu, width, step=12.5, offset=2.0)
    b = nz.line_mask(base + drift, S.ppu, width, step=12.5, offset=2.0)
    return np.maximum(a, b)


def motif_echoes(S, dev, width):
    """Delay: one hill that returns again and again, each time lower."""
    w, h = dev["size"]
    warp = nz.smooth_noise(S.X.shape, 60 * S.ppu, 61, 2) * 10
    warp2 = nz.smooth_noise(S.X.shape, 60 * S.ppu, 62, 2) * 10
    f = np.zeros(S.X.shape, np.float32)
    for k in range(6):
        x, s, a = 48 + 78 * k, 34.0 * 0.95 ** k, 1.0 * 0.76 ** k
        f += a * np.exp(-((S.X + warp - x) ** 2 / (2 * s * s) + (S.Y + warp2 - 232 + 4 * k) ** 2 / (2 * (s * 1.9) ** 2)))
    f += 0.12 * nz.smooth_noise(S.X.shape, 120 * S.ppu, 63, 1)
    return nz.line_mask(f, S.ppu, width, step=0.092, offset=0.045)


def motif_halls(S, dev, width):
    """Reverb: walls of ever larger rooms around one point."""
    foot = [c for c in dev["controls"] if c["type"] == "foot"][0]
    n = nz.smooth_noise(S.X.shape, 80 * S.ppu, 71, 2)
    n2 = nz.smooth_noise(S.X.shape, 80 * S.ppu, 72, 2)
    dx, dy = np.abs(S.X + 9 * n - foot["x"]) / 0.80, np.abs(S.Y + 9 * n2 - foot["y"])
    r = (dx ** 3.2 + dy ** 3.2) ** (1 / 3.2)
    return nz.line_mask(np.log(np.maximum(r, 1.0) + 26.0), S.ppu, width, step=0.092, offset=0.02)


MOTIFS = {"press": motif_press, "hills": motif_hills, "fan": motif_fan, "terraces": motif_terraces, "octaves": motif_octaves,
          "torn": motif_torn, "drift": motif_drift, "echoes": motif_echoes, "halls": motif_halls}


def print_controls(S, dev, ring, size=12.5, weight=650, drop=None):
    """Scales, labels and position marks of all controls."""
    for c in dev["controls"]:
        x, y, r = c["x"], c["y"], c["size"] / 2
        if c["type"] == "knob":
            S.scale_ring(x, y, r + ring)
            S.text(c["label"].upper(), x, y + c.get("labelDy", drop or r + ring + 6.2), c.get("labelSize", size), weight=weight,
                   track=0.05 if "labelSize" not in c else 0.02)
        elif c["type"] == "fader":
            half = c["travel"] / 2
            m = np.zeros(S.X.shape, np.float32)
            for i in range(5):
                yy = y - half + c["travel"] * i / 4
                ln = 3.4 if i in (0, 2, 4) else 2.2
                q = np.maximum(np.abs(np.abs(S.X - x) - 7.0 - ln / 2) - ln / 2, np.abs(S.Y - yy) - 0.42)
                m = np.maximum(m, np.clip(0.5 - q * S.ppu, 0, 1))
            S.add(m)
            S.keep_box(x - 11.4, y - half - 10, 22.8, c["travel"] + 20)
        elif c["type"] == "lamp":
            S.keep_disc(x, y, r + 2.5)
        elif c["type"].startswith("toggle"):
            if "label" in c:
                S.text(c["label"].upper(), x, y + c.get("labelDy", drop or 37.0), size, weight=weight)
            marks = c.get("marks", [])
            rows = {2: (12.5, -12.5), 3: (15.0, 0.0, -15.0)}.get(len(marks), ())
            for s, dy in zip(marks, rows):
                S.text(s, x + 22, y + dy - 2.0, 12.0, weight=600, track=0.03, align="l")
        elif c["type"] == "foot" and "label" in c:
            S.text(c["label"].upper(), x, y + c.get("labelDy", 34.0), size, weight=weight)


def print_pedal(did, dev):
    w, h = dev["size"]
    S = Sheet(0, 0, w, h)
    print_controls(S, dev, *((5.0, 12.5) if h < 340 else (6.5, 14.0)))
    n = dev["name"]
    S.text(dev["title"], n["x"], n["y"], n["size"], "Unbounded", 620, 0.0, free=3.2)
    g = None
    if dev["motif"] in MOTIFS:
        inset = 13.0
        fh = nz.pedal_face_h(h)
        edge = nz.rounded_box_sdf(S.X, S.Y, w / 2, nz.DRAFT + fh / 2, w / 2 - inset, fh / 2 - inset + 1.5, 11)
        width = 0.66
        g = MOTIFS[dev["motif"]](S, dev, width)
        g *= np.clip(S.clear * S.ppu, 0, 1) * np.clip(-edge * S.ppu, 0, 1)
        g = drop_fragments(g, width, S.ppu, 22.0)
        g = np.maximum(g, np.clip(0.5 + (0.42 - np.abs(edge)) * S.ppu, 0, 1))      # neat line: the frame of the map
    foot = [c for c in dev["controls"] if c["type"] == "foot"]
    S.wear = scratches(S, sum(map(ord, did)), 90, [(c["x"], c["y"], 24) for c in foot])
    S.save(did, g)


# ---- wear -------------------------------------------------------------------------------------------

def scratches(S, seed, count, spots=()):
    """Hairline scratches: long faint ones everywhere, short ones clustered around the given spots."""
    rng = np.random.default_rng(seed)
    im = Image.new("L", S.size, 0)
    d = ImageDraw.Draw(im)
    for i in range(count):
        if spots and i % 3:
            x, y, r = spots[i % len(spots)]
            ang, q = rng.uniform(0, 2 * math.pi), r * rng.uniform(0.8, 2.2)
            cx, cy, ln = x + q * math.cos(ang), y + q * math.sin(ang), rng.uniform(3, 15)
        else:
            cx, cy, ln = S.x0 + rng.uniform(0, S.w), S.y0 + rng.uniform(0, S.h), rng.uniform(10, 60)
        a = rng.normal(0.9, 0.7)
        bend = rng.normal(0, 0.10)
        t = np.linspace(-0.5, 0.5, 9)
        px = (cx - S.x0 + ln * t * math.cos(a) - bend * ln * t * t * math.sin(a)) * S.ppu
        py = (cy - S.y0 + ln * t * math.sin(a) + bend * ln * t * t * math.cos(a)) * S.ppu
        d.line(list(zip(px, py)), fill=int(rng.uniform(50, 230)), width=1 if rng.random() < 0.8 else 2)
    return np.asarray(im, np.float32) / 255


# ---- Nyzyna 300 --------------------------------------------------------------------------------------

def grille_field(X, Y, tubes, cy, hw=35.0, hh=80.0, r=33.0):
    """Height map of the grille: six depressions, one per tube, in uneven ground. Zero = rim of the opening."""
    shape = X.shape
    ppu = shape[1] / (X.max() - X.min())
    wx, wy = nz.smooth_noise(shape, 58 * ppu, 21, 2) * 11, nz.smooth_noise(shape, 58 * ppu, 22, 2) * 11
    f = None
    for x in tubes:
        d = nz.rounded_box_sdf(X + wx, Y + wy, x, cy, hw, hh, r)
        f = d if f is None else -np.logaddexp(-f / 5.0, -d / 5.0) * 5.0
    return f


def print_grille(did, dev, ppu=6):
    g = dev["grille"]
    S = Sheet(g["x"], g["y"], g["w"], g["h"], ppu)
    X, Y, tubes = S.X, S.Y, dev["tubes"]
    cy = g["y"] + g["h"] / 2
    f = grille_field(X, Y, tubes, cy)
    gy, gx = np.gradient(f, 1.0 / ppu)
    grad = np.clip(np.hypot(gx, gy), 0.45, None)
    edge = -nz.rounded_box_sdf(X, Y, g["x"] + g["w"] / 2, cy, g["w"] / 2, g["h"] / 2, 4)
    idx = np.argmin(np.stack([np.abs(X - x) for x in tubes]), 0)
    tx = np.array(tubes, np.float32)[idx]
    dx, dy = X - tx, Y - cy
    # stretch the angle so that rays meet the tall openings at regular distances
    rng = np.random.default_rng(9)
    cut = np.zeros(X.shape, bool)
    levels = [12.0 + 11.2 * k for k in range(8)]
    for k, lv in enumerate(levels):
        band = np.abs(f - lv) / grad < 2.45
        solid = np.zeros(X.shape, bool)
        for i, x in enumerate(tubes):
            n = 7 + (k % 2)
            for a in np.linspace(0, 2 * math.pi, n, endpoint=False) + (0.35 if k % 2 else 0.0) + rng.uniform(-0.12, 0.12, n):
                ux, uy = math.cos(a), math.sin(a) * 1.7
                q = math.hypot(ux, uy)
                ux, uy = ux / q, uy / q
                solid |= (idx == i) & (np.abs(dx) < 72) & (dx * ux + dy * uy > 0) & (np.abs(dx * uy - dy * ux) < 4.6)
        cut |= band & ~solid & (edge > 8.5)
    hole = f < 0
    # inward ticks along the rim: the map sign for a depression
    for i, x in enumerate(tubes):
        rim = []
        for a in np.linspace(0, 2 * math.pi, 720, endpoint=False):
            rim.append((35 * np.sign(math.cos(a)) * abs(math.cos(a)) ** 0.7, 80 * np.sign(math.sin(a)) * abs(math.sin(a)) ** 0.85))
        rim, total = nz.resample_closed(np.array(rim), 24.0)
        t = np.roll(rim, -1, 0) - np.roll(rim, 1, 0)
        t /= np.hypot(*t.T)[:, None]
        for (rx, ry), (ax, ay) in zip(rim, t):
            nx, ny = -ay, ax                              # points into the opening
            if nx * rx + ny * ry > 0:
                nx, ny = -nx, -ny
            along, across = (dx - rx) * nx + (dy - ry) * ny, np.abs((dx - rx) * ax + (dy - ry) * ay)
            hole &= ~((idx == i) & (across < 1.25) & (along > -14) & (f > -7.5) & (along < 22))
    m = (cut | hole).astype(np.float32)
    m = gaussian_filter(m, 0.62 * ppu)                    # round the inner corners like a real laser cut
    open_ = m > 0.5
    d_in = distance_transform_edt(~open_) / ppu            # distance into the sheet
    sdf = np.where(open_, -distance_transform_edt(open_) / ppu, d_in)
    alpha = np.clip(0.5 + gaussian_filter(sdf, 0.8) * ppu, 0, 1)
    bevel = np.clip(d_in / 0.75, 0, 1)
    bevel = 1 - (1 - bevel) ** 2
    rgb = np.dstack([alpha, gaussian_filter(bevel, 0.5), np.clip(d_in / 6, 0, 1)])
    Image.fromarray((rgb * 255 + 0.5).astype(np.uint8)).save(os.path.join(nz.PRINTS, did + "_grille.png"), compress_level=3)


def print_corner(size=110, ppu=8):
    """Steel corner in distances from the two outer edges: R = sheet, G = rounded rim, B = pressed contour line."""
    ys, xs = np.mgrid[0:size * ppu, 0:size * ppu].astype(np.float32) / ppu
    a = np.arctan2(ys, xs)
    rad = np.hypot(xs, ys) * (1 + 0.07 * np.cos(4 * a))
    sdf = 70.0 - rad                                       # positive on the sheet
    line = np.exp(-((sdf - 8.0) / 1.0) ** 2)
    rgb = np.dstack([np.clip(0.5 + sdf * ppu * 0.5, 0, 1), np.clip(sdf / 1.6, 0, 1) ** 0.6, line])
    Image.fromarray((np.clip(rgb, 0, 1) * 255 + 0.5).astype(np.uint8)).save(os.path.join(nz.PRINTS, "corner.png"))


def print_amp300(did, dev):
    os.makedirs(nz.PRINTS, exist_ok=True)
    print_grille(did, dev)
    print_corner()
    p = dev["panel"]
    S = Sheet(p["x"], p["y"], p["w"], p["h"])
    for c in dev["controls"]:
        x, y, r = c["x"], c["y"], c["size"] / 2
        if c["type"] == "knob":
            S.scale_ring(x, y, r + 6.0, n=11, line=0.9, tick=3.0)
            S.text(c["label"].upper(), x, y + r + 12.5, 13.5, weight=700, track=0.07)
        elif c["type"].startswith("toggle"):
            S.text(c["label"].upper(), x, y + 32 + 12.5, 13.5, weight=700, track=0.07)
    n = dev["name"]
    word, num = dev["title"].split(" ")
    S.text(word, n["x"], n["y"] - 13, n["size"], "Unbounded", 600, 0.0)
    S.text(num, n["x"], n["y"] + 20, n["size"] * 1.18, "Unbounded", 300, 0.12)
    S.wear = scratches(S, 4, 70)
    S.save(did)


# ---- Nyzyna Drive and Nyzyna Split -------------------------------------------------------------------

def print_drive(did, dev):
    """R = lettering, G = thin contour cuts, B = the wide groove that glows with Drive."""
    w, h = dev["size"]
    S = Sheet(0, 0, w, h, 6)
    print_controls(S, dev, 6.5, 13.5, drop=45.0)
    n = dev["name"]
    a, b = dev["title"].split(" ")
    x = n["x"] - 118
    x += S.text(a, x, n["y"], n["size"], "Unbounded", 620, 0.0, align="l", free=5) + 9
    S.text(b, x, n["y"], n["size"], "Unbounded", 300, 0.02, align="l", free=5)
    t = S.X / w * 2 * math.pi
    noise = nz.smooth_noise(S.X.shape, 95 * S.ppu, 81, 2)
    mid = 162.0 + 5.5 * np.sin(1.7 * t + 0.5) + 3.0 * np.sin(4.1 * t + 1.0) + 5 * noise
    d = S.Y - mid
    fh = h - nz.DRIVE_DEPTH * nz.ST
    edge = nz.rounded_box_sdf(S.X, S.Y, w / 2, fh / 2, w / 2 - 20, fh / 2 - 18, 14)
    gy = np.gradient(d, 1.0 / S.ppu)
    slope = np.hypot(*gy)
    inside = np.clip(-edge * S.ppu, 0, 1)
    groove = np.clip(0.5 + (2.0 - np.abs(d) / slope) * S.ppu, 0, 1) * inside
    # terraces above and below the river: contour lines that open up away from it
    v = np.sign(d) * (np.abs(d) + 0.0)
    far = nz.smooth_noise(S.X.shape, 70 * S.ppu, 82, 2)
    f = v + 13 * far * np.clip((np.abs(d) - 6) / 60, 0, 1)
    g = nz.line_mask(np.sign(f) * np.maximum(np.abs(f) - 7.0, 0) ** 0.86, S.ppu, 0.85, step=5.4, offset=2.7)
    g *= np.clip(S.clear * S.ppu, 0, 1) * inside * (np.abs(d) > 6.0) * (np.abs(f) < 31.0)
    g = drop_fragments(g, 0.85, S.ppu, 40.0)
    ink = np.asarray(S.ink)
    rgb = np.dstack([ink, (g * 255).astype(np.uint8), (groove * 255).astype(np.uint8)])
    Image.fromarray(rgb).save(os.path.join(nz.PRINTS, did + ".png"), compress_level=3)
    print("print", did, rgb.shape)


def print_split(did, dev):
    w, h = dev["size"]
    S = Sheet(0, 0, w, h, 6)
    print_controls(S, dev, 6.0, 13.5, drop=45.0)
    y0, y1 = nz.rack_face(h)
    for g in dev["groups"]:
        S.text(g["title"].upper(), g["x"] + 14, y0 + 15.5, 14.5, "SofiaSansSemiCondensed", 750, 0.10, align="l")
    aa = lambda d: np.clip(0.5 - d * S.ppu, 0, 1)
    # group borders are short bundles of contour lines
    G = np.zeros(S.X.shape, np.float32)
    ends = [g["x"] + g["w"] + 5 for g in dev["groups"][:-1]]
    for k, x in enumerate(ends):
        for j, o in enumerate((-5.0, 0.0, 5.0)):
            c = x + o * (1 + 0.5 * np.sin(S.Y / 21.0 + k)) + 3.2 * np.sin(S.Y / 26.0 + 2.1 * k)
            G = np.maximum(G, aa(np.maximum(np.abs(S.X - c) - 0.45, np.abs(S.Y - (y0 + y1) / 2) - ((y1 - y0) / 2 - 12))))
    G *= np.clip(S.clear * S.ppu, 0, 1)
    rgb = np.dstack([np.asarray(S.ink), (G * 255).astype(np.uint8), np.zeros(S.X.shape, np.uint8)])
    Image.fromarray(rgb).save(os.path.join(nz.PRINTS, did + ".png"), compress_level=3)
    print("print", did, rgb.shape)


def print_capture(did, dev):
    """R = lettering, G = thin contour lines between the display and the controls."""
    print_corner()
    w, h = dev["size"]
    S = Sheet(0, 0, w, h, 6)
    print_controls(S, dev, 6.0, 13.5, drop=45.0)
    n, d = dev["name"], dev["display"]
    a, b = dev["title"].split(" ")
    x = n["x"] + S.text(a, n["x"], n["y"], n["size"], "Unbounded", 620, 0.0, align="l", free=5) + 9
    S.text(b, x, n["y"], n["size"], "Unbounded", 300, 0.02, align="l", free=5)
    S.keep_box(d["x"] - 7, d["y"] - 7, d["w"] + 14, d["h"] + 14, 12)
    t = S.X / w * 2 * math.pi
    mid = d["y"] + d["h"] + 26 + 3.0 * np.sin(2.3 * t + 0.8) + 1.8 * np.sin(5.1 * t) + 3 * nz.smooth_noise(S.X.shape, 80 * S.ppu, 91, 2)
    v = S.Y - mid
    g = nz.line_mask(v, S.ppu, 0.85, step=5.6) * (np.abs(v) < 12.0)
    g *= np.clip(S.clear * S.ppu, 0, 1) * (np.abs(S.X - w / 2) < d["w"] / 2)
    g = drop_fragments(g, 0.85, S.ppu, 40.0)
    rgb = np.dstack([np.asarray(S.ink), (g * 255).astype(np.uint8), np.zeros(S.X.shape, np.uint8)])
    Image.fromarray(rgb).save(os.path.join(nz.PRINTS, did + ".png"), compress_level=3)
    print("print", did, rgb.shape)


def main(names):
    L = nz.load_layout()["devices"]
    for did in names or [k for k, v in L.items()]:
        dev = L[did]
        nz.set_view(dev.get("view", "floor"))
        {"pedal": print_pedal, "amp300": print_amp300, "drive": print_drive, "rack": print_split, "capture": print_capture, "cab": lambda *a: print_corner()}[dev["kind"]](did, dev)


if __name__ == "__main__":
    main(sys.argv[1:])
