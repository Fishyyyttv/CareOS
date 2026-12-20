#!/usr/bin/env python3
"""Cut the static fonts the scalable text engine (gui/vfont.c) draws from.

stb_truetype cannot read variable fonts, so every weight in use is pinned here,
and only the Latin, Greek and Cyrillic letters are kept. Run once (needs
fonttools) and commit fonts/scaled/; the kernel build never runs this script.
"""
import os
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer
from fontTools import subset

KEEP = [*range(0x20, 0x7F), *range(0xA0, 0x180), *range(0x2BB, 0x2DE), *range(0x370, 0x3CF), *range(0x400, 0x460),
        *range(0x2010, 0x2028), 0x2030, 0x2032, 0x2033, 0x2039, 0x203A, 0x20AC, 0x2116, 0x2122, 0x2190, 0x2191, 0x2192, 0x2193, 0x2212, 0x2248, 0x2260, 0x2264, 0x2265]
CUTS = [("Onest-VF", {"wght": 500}, "ui"), ("Onest-VF", {"wght": 600}, "ui_bold"),
        ("BricolageGrotesque-VF", {"wght": 700, "wdth": 100, "opsz": 28}, "display"),
        ("BricolageGrotesque-VF", {"wght": 700, "wdth": 100, "opsz": 96}, "display_big"),
        ("JetBrainsMono-Regular", None, "mono"), ("JetBrainsMono-Bold", None, "mono_bold")]
root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "fonts")
for src, axes, name in CUTS:
    f = TTFont(os.path.join(root, src + ".ttf"))
    if axes:
        f = instancer.instantiateVariableFont(f, axes)
    o = subset.Options()
    o.layout_features = ["kern"]
    o.hinting = False
    o.name_IDs = [0, 1, 2, 13, 14]
    o.notdef_outline = True
    s = subset.Subsetter(o)
    s.populate(unicodes=KEEP)
    s.subset(f)
    out = os.path.join(root, "scaled", name + ".ttf")
    f.save(out)
    print(name, os.path.getsize(out), len(f.getBestCmap()))
