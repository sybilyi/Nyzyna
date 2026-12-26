"""Turn raw linear renders into the shipped WebP files (system Python: numpy, Pillow).

Usage: python finish.py <job> [...]
"""
import os
import sys
import time

import numpy as np
from PIL import Image
from scipy.ndimage import distance_transform_edt, gaussian_filter

import nyzlib as nz

LAYOUT = nz.load_layout()
PPU = LAYOUT["pixelsPerUnit"]
RNG = np.random.default_rng(3)


def tone(x, knee=0.55, white=1.0):
    """Identity up to the knee, then a soft photographic shoulder towards 1."""
    s = white - knee
    return np.where(x <= knee, x, knee + s * (1 - np.exp(-np.maximum(x - knee, 0) / s)))


def oetf(x):
    x = np.clip(x, 0, 1)
    return np.where(x <= 0.0031308, x * 12.92, 1.055 * x ** (1 / 2.4) - 0.055)


EXPOSURE = 0.88


def develop(raw, exposure=EXPOSURE, dither=0.5):
    """Linear premultiplied to 8-bit straight alpha. Dither only for large plates: it ruins lossless compression."""
    raw = raw.astype(np.float32)
    a = np.clip(raw[..., 3:], 0, 1)
    c = raw[..., :3] / np.maximum(a, 1e-4) * exposure
    peak = c.max(-1, keepdims=True)                        # very bright colours lose saturation, as on film
    c = c + (peak - c) * np.clip((peak - 1.2) / 6.0, 0, 0.6)
    c = oetf(tone(c))
    noise = RNG.uniform(-dither, dither, c.shape[:2] + (1,)) if dither else 0.0
    rgb = np.clip(c * 255 + noise, 0, 255)
    rgb = np.where(a > 1 / 510, rgb, 0)
    return np.dstack([np.round(rgb), np.round(a * 255)]).astype(np.uint8)


def save(path, arr, quality=None):
    """Write next to the project's other intermediate files and move the finished picture into place: the program and
    git read assets/img at any time and must never meet a half-written file."""
    full = os.path.join(nz.STAGE or nz.ASSETS, path)
    os.makedirs(os.path.dirname(full), exist_ok=True)
    tmp = os.path.join(nz.BUILD, "%s.%d.tmp" % (os.path.basename(path), os.getpid()))
    im = Image.fromarray(arr)
    if quality is None:
        im.save(tmp, "WEBP", lossless=True, quality=90, method=6, exact=False)
    else:
        im.save(tmp, "WEBP", quality=quality, alpha_quality=100, method=6)
    for k in range(40):
        try:
            os.replace(tmp, full)
            break
        except PermissionError:                            # Windows: somebody is reading the old one
            if k == 39:
                raise
            time.sleep(0.25)
    print("%-28s %5d x %-5d %7.0f KB" % (path, im.width, im.height, os.path.getsize(full) / 1024))


def falloff(h, w, dev, lo=0.80):
    """Light falls off across a real object: bright top left, darker bottom right (kept mild, sprites do not get it)."""
    l, t, r, b = dev["margin"]
    dw, dh = dev["size"]
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    u = np.clip((x / PPU - l) / dw, 0, 1)
    v = np.clip((y / PPU - t) / dh, 0, 1)
    if dev.get("view") == "standing":                      # lit from above: the lower part of an upright front gets darker
        d = np.clip(u * 0.22 + v * 0.78, 0, 1)
        return (1.08 + (0.76 - 1.08) * d ** 1.2)[..., None]
    d = np.clip(u * 0.45 + v * 0.55, 0, 1)
    return (1.06 + (lo - 1.06) * d ** 1.15)[..., None]


def light_under_controls(raw, bare, dev):
    """A hidden control leaves a black contact area. Replace it by the lit surface in a soft contact shadow, so a
    control that is missing or still loading does not look like a hole."""
    l, t = dev["margin"][:2]
    y, x = np.mgrid[0:raw.shape[0], 0:raw.shape[1]].astype(np.float32)
    x, y = (x + 0.5) / PPU - l, (y + 0.5) / PPU - t
    out = raw.copy()
    for c in dev["controls"]:
        if c["type"] == "fader":
            continue
        inside = c["size"] * 0.485 - 0.6 - np.hypot(x - c["x"], (y - c["y"]) / nz.CT)
        q = np.clip(inside / (c["size"] * 0.22), 0, 1)
        lit = (0.06 + 0.54 * q * q * (3 - 2 * q)) * (inside > 0)
        out[..., :3] = np.maximum(out[..., :3], bare[..., :3] * lit[..., None])
    return out


def device(did):
    dev = LAYOUT["devices"][did]
    nz.set_view(dev.get("view", "floor"))
    raw = np.load(os.path.join(nz.RAW, did + ".npy")).astype(np.float32)
    if dev["controls"]:
        raw = light_under_controls(raw, np.load(os.path.join(nz.RAW, did + "_bare.npy")).astype(np.float32), dev)
    raw[..., :3] *= falloff(raw.shape[0], raw.shape[1], dev)
    save(dev["image"], develop(raw), 95)
    sh = np.load(os.path.join(nz.RAW, did + "_shadow.npy")).astype(np.float32)[..., 0]
    h, w = sh.shape
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    edge = np.minimum(np.minimum(x, w - 1 - x), np.minimum(y, h - 1 - y)) / (min(dev["margin"]) * w / (dev["size"][0] + dev["margin"][0] + dev["margin"][2]) * 0.95)
    win = np.clip(edge, 0, 1)
    sh = sh * win * win * (3 - 2 * win)
    a = np.clip(sh * 255 + RNG.uniform(-0.5, 0.5, sh.shape), 0, 255).round().astype(np.uint8)
    save(dev["shadow"], np.dstack([np.zeros_like(a)] * 3 + [a]), 90)


def lin(x):
    return np.where(x <= 0.04045, x / 12.92, ((x + 0.055) / 1.055) ** 2.4)


def light_layer(rgb, under, whiten=0.9):
    """Light to a layer for ordinary source-over blending.

    rgb = linear light, under = the 8-bit sRGB picture (or one colour) it falls on. The layer is solved so that at full
    opacity the blend gives exactly what adding the light in linear space would give: dim orange light stays warm
    instead of turning olive. Alpha is the smallest value that can do it."""
    B = np.broadcast_to(np.asarray(under, np.float32) / 255.0, rgb.shape)
    peak = np.maximum(rgb.max(-1, keepdims=True), 1e-6)
    t = tone(peak)                                         # compress brightness only, so orange never turns yellow
    c = rgb / peak * t
    hot = np.clip((peak - 1.0) / 7.0, 0, 1)
    c = c + (np.array([1.0, 0.74, 0.40]) * t - c) * hot * whiten
    D = np.maximum(oetf(lin(B) + c * (1 - lin(B))), B)
    a = ((D - B) / np.maximum(1 - B, 1e-3)).max(-1, keepdims=True)
    straight = np.where(a > 1e-4, (D - B * (1 - a)) / np.maximum(a, 1e-4), 0)
    a8 = np.clip(a * 255 + RNG.uniform(-0.5, 0.5, a.shape), 0, 255).round()
    return np.dstack([np.round(np.clip(straight, 0, 1) * 255) * (a8 > 0), a8]).astype(np.uint8)


def bloom(rgb, parts):
    out = rgb.copy()
    for sigma, gain in parts:
        out += gain * np.dstack([gaussian_filter(rgb[..., i], sigma * PPU) for i in range(3)])
    return out


def glow(did, gain=1.0):
    raw = np.load(os.path.join(nz.RAW, did + "_glow.npy")).astype(np.float32)[..., :3] * gain
    peak = np.maximum(raw.max(-1, keepdims=True), 1e-6)
    raw = raw / peak * np.minimum(peak, 12.0)               # limit the brightness, keep the hue
    raw = bloom(raw, ((1.0, 0.25), (4.0, 0.12), (14.0, 0.10)))
    raw = np.maximum(raw - 0.0012, 0)                      # nothing far away from the tubes
    under = np.asarray(Image.open(nz.find_image(LAYOUT["devices"][did]["image"])).convert("RGB"))
    save(LAYOUT["devices"][did]["tubeGlow"], light_layer(raw, under), 92)


def line_glow(did):
    """The resin-filled groove of the Drive: the print mask itself shines, its light spills over the metal."""
    dev = LAYOUT["devices"][did]
    under = np.asarray(Image.open(nz.find_image(dev["image"])).convert("RGB"))
    h, w = under.shape[:2]
    l, t = dev["margin"][:2]
    m = Image.open(os.path.join(nz.PRINTS, did + ".png")).getchannel("B")
    m = m.resize((dev["size"][0] * PPU, dev["size"][1] * PPU), Image.LANCZOS)
    M = np.zeros((h, w), np.float32)
    M[t * PPU:t * PPU + m.height, l * PPU:l * PPU + m.width] = np.asarray(m, np.float32) / 255
    depth = distance_transform_edt(M > 0.5) / (2.0 * PPU)      # 0 at the rim, 1 in the middle of the groove
    core = np.clip((gaussian_filter(depth, 0.7) - 0.25) / 0.6, 0, 1)[..., None]
    rgb = M[..., None] * (np.array([0.95, 0.24, 0.028]) * (1 - core) + np.array([2.6, 1.55, 0.72]) * core)
    spill = sum(g * gaussian_filter(M, s * PPU) for s, g in ((1.6, 0.45), (6.0, 0.60), (20.0, 0.70)))
    rgb = rgb + (spill * (1 - M))[..., None] * np.array([1.0, 0.30, 0.045])
    body = np.asarray(Image.open(nz.find_image(dev["image"])).getchannel("A"), np.float32) / 255
    save(dev["lineGlow"], light_layer(np.maximum(rgb - 0.001, 0) * body[..., None], under, whiten=0.0), 92)


def lamp_glow(sid, radius):
    """Light of a lamp: halo in the eye plus the spill on the plate, drawn over the lit lamp."""
    sp = LAYOUT["sprites"][sid]
    w, h = sp["frame"]
    lift = -1.2 if sp.get("view") == "standing" else 0.6       # where the dome of the lens appears above its foot
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    r = np.hypot((x + 0.5 - sp["anchor"][0]) / PPU, (y + 0.5 - sp["anchor"][1] + lift * PPU) / PPU) / radius
    lim = min(w, h) / 2 / PPU / radius
    win = np.clip((lim - r) / (lim * 0.35), 0, 1)
    win = win * win * (3 - 2 * win)
    # the lens itself stays free: its frame already holds the white-hot centre
    q = np.clip((r - 0.40) / 0.55, 0, 1)
    a = (0.20 * np.exp(-np.maximum(r - 0.9, 0) / 0.45) + 0.100 * np.exp(-r / 1.1) + 0.012 * np.exp(-r / 2.2)) * q * q * (3 - 2 * q)
    col = np.array([1.0, 0.36, 0.06])[None, None] * (a * win)[..., None] * 1.5
    save(sp["file"], light_layer(col, (78, 76, 70)))


def atlas(sid):
    sp = LAYOUT["sprites"][sid]
    raw = np.load(os.path.join(nz.RAW, sid + ".npy"))
    n, h, w = raw.shape[:3]
    assert (w, h) == tuple(sp["frame"]) and n == sp["frames"], (sid, raw.shape)
    cols = sp["cols"]
    rows = -(-n // cols)
    img = np.zeros((rows * h, cols * w, 4), np.uint8)
    for i in range(n):
        f = develop(raw[i], dither=0)
        rim = max(f[:2, :, 3].max(), f[-2:, :, 3].max(), f[:, :2, 3].max(), f[:, -2:, 3].max())
        if f[..., 3].max() < 200:
            raise SystemExit("%s: frame %d is empty" % (sid, i))
        if rim > 2:
            print("WARNING %s frame %d touches its border (alpha %d)" % (sid, i, rim))
        y, x = divmod(i, cols)
        img[y * h:(y + 1) * h, x * w:(x + 1) * w] = f
    save(sp["file"], img)


def main(names):
    for n in names:
        if n in LAYOUT["devices"]:
            device(n)
            if "tubeGlow" in LAYOUT["devices"][n]:
                glow(n)
            if "lineGlow" in LAYOUT["devices"][n]:
                line_glow(n)
        elif n == "lamp_glow":
            lamp_glow(n, 8.0)
        elif n == "lamp_small_glow":
            lamp_glow(n, 4.2)
        elif n == "jewel_glow":
            lamp_glow(n, 14.0)
        else:
            atlas(n)


if __name__ == "__main__":
    main(sys.argv[1:])
