"""Draws the program icon: the mark of src/ui/Theme.cpp (drawMark) on a dark tile.

Usage: python scripts/make_icon.py      (needs Pillow; writes assets/icon)

Two versions, because three thin rings turn to mud at 16 pixels: the small one has two thick rings.
"""
import math
import pathlib

from PIL import Image, ImageDraw

OUT = pathlib.Path(__file__).resolve().parent.parent / "assets" / "icon"
TOP, BOTTOM, EDGE, INK = (0x2B, 0x32, 0x2F), (0x0F, 0x12, 0x11), (0x4A, 0x55, 0x50), (0xEC, 0xEF, 0xE8)


def ring(cx, cy, r, k):
    def point(a, sx=1.08, sy=0.92):
        d = r * k * (1 + 0.10 * math.cos(2 * a + 0.7) + 0.07 * math.cos(3 * a - 0.4))
        return cx + sx * d * math.cos(a), cy + sy * d * math.sin(a)
    return point


def icon(size, rings, width, ticks, reach):
    s = size * 4  # drawn large, scaled down once
    tile = Image.new("RGB", (1, s))
    for y in range(s):
        tile.putpixel((0, y), tuple(round(a + (b - a) * y / s) for a, b in zip(TOP, BOTTOM)))
    tile = tile.resize((s, s))
    mask = Image.new("L", (s, s), 0)
    box, corner = (s * 0.02, s * 0.02, s * 0.98, s * 0.98), s * 0.21
    ImageDraw.Draw(mask).rounded_rectangle(box, corner, fill=255)
    d = ImageDraw.Draw(tile)
    d.rounded_rectangle(box, corner, outline=EDGE, width=max(1, round(s * 0.012)))
    # The rings are lopsided: centre what is seen, not the middle point.
    xs, ys = zip(*(ring(0, 0, 1, rings[0])(2 * math.pi * i / 360) for i in range(360)))
    r = 2 * s * reach / (max(xs) - min(xs))
    cx, cy, w = s / 2 - r * (max(xs) + min(xs)) / 2, s / 2 - r * (max(ys) + min(ys)) / 2, round(r * width)
    for k in rings:
        at = ring(cx, cy, r, k)
        points = [at(2 * math.pi * i / 360) for i in range(361)]
        d.line(points, fill=INK, width=w)
        for x, y in points:  # round joints
            d.ellipse((x - w / 2, y - w / 2, x + w / 2, y + w / 2), fill=INK)
        if k == 0.60 and ticks:
            for i in range(9):
                a = 2 * math.pi * i / 9
                d.line((*at(a), *at(a, 0.828, 0.7084)), fill=INK, width=w)
    out = Image.new("RGBA", (s, s))
    out.paste(tile, mask=mask)
    return out.resize((size, size), Image.LANCZOS)


OUT.mkdir(parents=True, exist_ok=True)
icon(256, (0.86, 0.60, 0.34), 0.075, True, 0.36).save(OUT / "nyzyna.png")
icon(32, (0.86, 0.40), 0.17, False, 0.355).save(OUT / "nyzyna_small.png")
