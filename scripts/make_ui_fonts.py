"""Cuts three static weights of Geologica for the interface: Latin and Ukrainian only, equal-width digits by default.

Usage: python scripts/make_ui_fonts.py      (needs fontTools; writes assets/fonts/ui)
"""
import pathlib

from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont

FONTS = pathlib.Path(__file__).resolve().parent.parent / "assets" / "fonts"
CHARS = [*range(0x20, 0x180), *range(0x400, 0x460), 0x490, 0x491, *range(0x2010, 0x2031), 0x2039, 0x203A, 0x2116, 0x2212, 0x2264, 0x2265]

for weight, name in ((400, "Regular"), (500, "Medium"), (600, "SemiBold")):
    font = TTFont(FONTS / "Geologica.ttf")
    font = instantiateVariableFont(font, {a.axisTag: weight if a.axisTag == "wght" else a.defaultValue for a in font["fvar"].axes})
    options = subset.Options()
    options.layout_features = ["*"]
    cutter = subset.Subsetter(options)
    cutter.populate(unicodes=CHARS)
    cutter.subset(font)

    gsub = font["GSUB"].table
    tabular = {}
    for record in gsub.FeatureList.FeatureRecord:
        if record.FeatureTag == "tnum":
            for index in record.Feature.LookupListIndex:
                for table in gsub.LookupList.Lookup[index].SubTable:
                    tabular.update(getattr(table, "ExtSubTable", table).mapping)
    for table in font["cmap"].tables:
        table.cmap = {code: tabular.get(glyph, glyph) for code, glyph in table.cmap.items()}

    family = "Nyzyna UI " + name
    for record in font["name"].names:
        text = {1: family, 2: "Regular", 4: family, 6: "NyzynaUI-" + name, 16: family, 17: "Regular"}.get(record.nameID)
        if text:
            record.string = text
    path = FONTS / "ui" / ("NyzynaUI-%s.ttf" % name)
    path.parent.mkdir(exist_ok=True)
    font.save(path)

    cmap = TTFont(path).getBestCmap()
    widths = {TTFont(path)["hmtx"][cmap[ord(d)]][0] for d in "0123456789"}
    missing = [hex(ord(c)) for c in "абвгґдеєжзиіїйклмнопрстуфхцчшщьюя№«»−×–—’" if ord(c) not in cmap]
    print(path.name, path.stat().st_size, "digit widths", widths, "missing", missing)
