"""Compose screens from layout.json and the shipped sprites exactly as the program does.

Usage: python compose_preview.py [name ...]     names: every device id and every key of JOBS
Writes PNG files to assets/blender/preview.
"""
import os
import sys

import numpy as np
from PIL import Image

import nyzlib as nz

LAYOUT = nz.load_layout()
PPU = LAYOUT["pixelsPerUnit"]
OUT = os.path.join(nz.HERE, "preview")
CACHE = {}


def load(path):
    if path not in CACHE:
        CACHE[path] = Image.open(nz.find_image(path)).convert("RGBA")
    return CACHE[path]


def premul_resize(im, size):
    """Resample with premultiplied alpha, as a correct renderer does."""
    if im.size == size:
        return im
    a = np.asarray(im, np.float32) / 255
    p = a.copy()
    p[..., :3] *= a[..., 3:]
    ch = [np.asarray(Image.fromarray(p[..., i]).resize(size, Image.LANCZOS)) for i in range(4)]
    al = np.clip(ch[3], 0, 1)
    rgb = [np.clip(c / np.maximum(al, 1e-4), 0, 1) for c in ch[:3]]
    return Image.fromarray((np.dstack(rgb + [al]) * 255 + 0.5).astype(np.uint8))


class Canvas:
    def __init__(self, w, h, scale, bg=None):
        self.s = scale
        self.im = bg.convert("RGBA") if bg else stage(int(w * scale), int(h * scale))

    def draw(self, im, x, y, w, h, opacity=1.0):
        """Source-over at layout position x, y with size w, h."""
        px, py = round(x * self.s), round(y * self.s)
        im = premul_resize(im, (max(round(w * self.s), 1), max(round(h * self.s), 1)))
        if opacity < 1:
            a = np.asarray(im).copy()
            a[..., 3] = (a[..., 3] * opacity).round()
            im = Image.fromarray(a)
        layer = Image.new("RGBA", self.im.size, (0, 0, 0, 0))
        layer.paste(im, (px, py))
        self.im = Image.alpha_composite(self.im, layer)

    def sprite(self, sid, frame, x, y, opacity=1.0, k=1.0, size=None):
        sp = LAYOUT["sprites"][sid]
        fw, fh = sp["frame"]
        r, c = divmod(frame, sp["cols"])
        sheet = load(sp["file"])
        if not 0 <= frame < sp["frames"] or sheet.width != sp["cols"] * fw or sheet.height < (r + 1) * fh:
            raise SystemExit("%s: frame %d does not exist in %s %s" % (sid, frame, sp["file"], sheet.size))
        f = sheet.crop((c * fw, r * fh, (c + 1) * fw, (r + 1) * fh))
        if f.getchannel("A").getextrema()[1] < 40:
            raise SystemExit("%s: frame %d of %s is empty" % (sid, frame, sp["file"]))
        if size:
            k *= size / sp["size"]
        self.draw(f, x - sp["anchor"][0] / PPU * k, y - sp["anchor"][1] / PPU * k, fw / PPU * k, fh / PPU * k, opacity)

    def rect(self, did, x, y):
        d = LAYOUT["devices"][did]
        l, t, r, b = d["margin"]
        return x - l, y - t, d["size"][0] + l + r, d["size"][1] + t + b

    def shadow(self, did, x, y):
        self.draw(load(LAYOUT["devices"][did]["shadow"]), *self.rect(did, x, y))

    def device(self, did, x, y, values=None, on=True, tubes=0.8):
        d = LAYOUT["devices"][did]
        values = values or {}
        self.draw(load(d["image"]), *self.rect(did, x, y))
        if on and "tubeGlow" in d:
            self.draw(load(d["tubeGlow"]), *self.rect(did, x, y), opacity=tubes)
        if on and "lineGlow" in d:
            self.draw(load(d["lineGlow"]), *self.rect(did, x, y), opacity=tubes)
        glows = []
        for c in d["controls"]:
            v = values.get(c["param"], 0.5 if c["type"] == "knob" else 1.0)
            sp = LAYOUT["sprites"][c["sprite"]]
            if c["type"] == "fader":
                self.sprite(c["sprite"], 0, x + c["x"], y + c["y"] + (0.5 - v) * c["travel"])
                continue
            if sp["status"] != "done":
                raise SystemExit("%s.%s: sprite %s has no artwork yet" % (did, c["param"], c["sprite"]))
            if c["type"] == "knob":
                f = round(v * (sp["frames"] - 1))
            else:
                if c["param"] in ("on", "power", "distortion", "tap") and c["type"] != "toggle2":
                    v = 1.0 if on else 0.0
                st = c["states"]
                f = st[min(int(v * len(st)), len(st) - 1)]
            self.sprite(c["sprite"], f, x + c["x"], y + c["y"], size=c["size"])
            if c["type"] == "lamp" and f:
                glows.append((sp["glow"], c))
        for g, c in glows:
            self.sprite(g, 0, x + c["x"], y + c["y"])

    def save(self, name):
        os.makedirs(OUT, exist_ok=True)
        p = os.path.join(OUT, name + ".png")
        self.im.convert("RGB").save(p)
        print(p, self.im.size)


def stage(w, h):
    """The dark stage of the spec: radial #1D2220 to #0F1211 plus one level of noise against banding."""
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    r = np.clip(np.hypot((x / w - 0.5) / 0.62, (y / h - 0.42) / 0.75), 0, 1)
    r = r * r * (3 - 2 * r)
    a, b = np.array([0x1D, 0x22, 0x20], np.float32), np.array([0x0F, 0x12, 0x11], np.float32)
    c = a + (b - a) * r[..., None] + np.random.default_rng(1).uniform(-0.6, 0.6, (h, w, 1))
    return Image.fromarray(np.clip(c, 0, 255).round().astype(np.uint8)).convert("RGBA")


OFF = ("octaver", "fuzz")                                   # shown switched off, to compare the lamps
VALUES = {
    "autowah": {"sensitivity": 0.66, "range": 0.4, "attack": 0.2, "decay": 0.55},
    "digitalwah": {"step%d" % (i + 1): v for i, v in enumerate((0.2, 0.55, 0.85, 0.4, 0.95, 0.6, 0.3, 0.75))} |
                  {"runStep%d" % (i + 1): float(i == 4) for i in range(8)} | {"interval": 0.5},
    "octaver": {"dry": 0.8, "octave1": 0.6, "octave2": 0.25},
    "fuzz": {"gain": 0.85, "level": 0.45, "tone": 0.35, "mix": 0.7},
    "chorus": {"rate": 0.3, "depth": 0.6, "mix": 0.45, "stereo": 1.0},
    "delay": {"mix": 0.35, "time": 0.55, "feedback": 0.4, "tone": 0.6, "tapeSat": 0.3, "tapeMod": 0.2, "sync": 1.0, "pingPong": 0.0},
    "reverb": {"size": 0.7, "tone": 0.45, "mix": 0.3},
    "drive": {"master": 0.5, "blend": 0.7, "level": 0.6, "drive": 0.75, "bass": 0.6, "loMids": 0.4, "hiMids": 0.55, "treble": 0.5,
              "attack": 0.5, "grunt": 1.0, "loMidsFreq": 0.0, "hiMidsFreq": 0.5, "character": 1.0},
    "split": {"compression": 0.5, "lowPass": 0.4, "lowLevel": 0.6, "midDrive": 0.45, "midLevel": 0.55, "highDrive": 0.7, "highPass": 0.35,
              "highLevel": 0.4, "midOn": 0.0},
    "compressor": {"comp": 0.62, "level": 0.5, "blend": 0.8},
    "overdrive": {"drive": 0.7, "tone": 0.42, "level": 0.55},
    "amp300": {"gain": 0.7, "bass": 0.6, "mid": 0.4, "treble": 0.5, "master": 0.3},
}


def single(did, scale):
    w, h = LAYOUT["devices"][did]["size"]
    pad = 70
    c = Canvas(w + 2 * pad, h + 2 * pad, scale)
    c.shadow(did, pad, pad)
    c.device(did, pad, pad, VALUES.get(did))
    c.save(did)


def screen(name, scale=1.0):
    """A screen of the program without the code-drawn parts: stage area 1200 x 580 at the places from layout.json."""
    c = Canvas(1200, 580, scale)
    items = LAYOUT["screens"][name]
    for i in items:
        c.shadow(i["device"], i["x"], i["y"] - 180)
    for i in items:
        c.device(i["device"], i["x"], i["y"] - 180, VALUES.get(i["device"]), on=i["device"] not in OFF)
    return c


def cabs():
    """The three cabinets side by side, each with two microphones."""
    c = Canvas(1200, 580, 1.5)
    places = (("cab210", 25), ("cab810", 477), ("cabsplit", 752))
    for d, x in places:
        c.shadow(d, x, 60)
    for (d, x), mics in zip(places, (("stage_dyn", "fet_large"), ("kick_round", "broadcast_dyn"), ("studio_dyn", "ribbon_8"))):
        dev = LAYOUT["devices"][d]
        c.draw(load(dev["image"]), *c.rect(d, x, 60))
        for m, s, o in zip(mics, (dev["speakers"][0], dev["speakers"][-1]), (0.0, 0.45)):
            c.sprite("mic_" + m, 0, x + s["x"] + o * s["coneRadius"], 60 + s["y"], k=dev["micScale"])
    c.save("cabinets")


def mics():
    ids = [s for s in LAYOUT["sprites"] if s.startswith("mic_")]
    c = Canvas(1100, 420, 1.6)
    for i, s in enumerate(ids):
        c.sprite(s, 0, 110 + 210 * (i % 5), 55 + 200 * (i // 5))
    c.save("microphones")


def halo():
    """Edges of everything on white, mid grey and black, to find fringes."""
    ims = []
    for v in (255, 128, 0):
        c = Canvas(420, 400, 2, Image.new("RGB", (840, 800), (v, v, v)))
        for d, x, y in (("compressor", 0, 0), ("amp300", 0, 270), ("split", -640, 300), ("cab810", 300, -330)):
            r = c.rect(d, x, y)
            c.draw(load(LAYOUT["devices"][d]["image"]), *r)
        for x, y, s, f in ((222, 45, "knob_pedal", 30), (222, 100, "foot", 0), (222, 150, "bat", 2), (222, 190, "lamp", 0), (222, 225, "fader_cap_l", 0),
                           (280, 130, "knob_300", 40), (280, 200, "knob_drive", 70), (355, 130, "knob_split", 40), (355, 200, "bat_s", 0), (395, 200, "jewel", 0)):
            c.sprite(s, f, x, y)
        ims.append(c.im)
    sheet = Image.new("RGB", (840 * 3, 800))
    for i, im in enumerate(ims):
        sheet.paste(im.convert("RGB"), (840 * i, 0))
    sheet.save(os.path.join(OUT, "halo.png"))
    print(os.path.join(OUT, "halo.png"))


def knobs():
    """Every knob strip at five positions, on a neutral grey, 3 px per unit."""
    ids = [k for k in LAYOUT["sprites"] if k.startswith("knob")]
    c = Canvas(5 * 90, len(ids) * 90, 3, Image.new("RGB", (5 * 270, len(ids) * 270), (92, 92, 88)))
    for j, k in enumerate(ids):
        for i, f in enumerate((0, 25, 50, 75, 100)):
            c.sprite(k, f, 45 + 90 * i, 48 + 90 * j)
    c.save("knobs")


JOBS = {"halo": halo, "knobs": knobs, "cabinets": cabs, "microphones": mics}
for _n in ("pre", "post", "drive", "split", "amp300"):
    JOBS["screen_" + _n] = lambda n=_n: (screen(n).save("screen_%s_1200" % n), screen(n, 1.6).save("screen_%s_large" % n))


def main(names):
    for n in names or ["compressor", "overdrive", "amp300"] + list(JOBS):
        if n in JOBS:
            JOBS[n]()
        else:
            single(n, 1.5 if LAYOUT["devices"][n]["size"][0] > 500 else 3)


if __name__ == "__main__":
    main(sys.argv[1:])
