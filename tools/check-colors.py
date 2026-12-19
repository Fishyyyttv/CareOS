#!/usr/bin/env python3
"""The token rule: no colour is written down outside gui/theme_defaults.h, and no
corner radius outside gui/tokens.h.

Run by make. Looks through gui/, apps/ and the few kernel files that draw for
0xRRGGBB literals and rgb(...) with numbers in it. Comments and strings are
skipped; so are masks such as 0xFFFFFF after '&'. A line that is right to have a
number that only looks like a colour says so with "not a colour".
"""
import re, sys, os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOME = "gui/theme_defaults.h"
# Pictures, not interface: their colours are the drawing itself.
ART = {
    "gui/pip/pip_art.c": "Pip, drawn",
    "gui/ui_glyph_data.h": "generated app icons",
}
KERNEL = ["kernel/recovery.c", "kernel/care_lang.c"]

LITERAL = re.compile(r"\b0[xX][0-9a-fA-F]{6}(?:[uU][lL]{0,2})?\b|\b(?:rgb|RGB)\s*\(\s*(?:0[xX][0-9a-fA-F]+|\d+)\s*,\s*(?:0[xX][0-9a-fA-F]+|\d+)\s*,")
OPAQUE  = re.compile(r"\b0[xX][fF]{2}[0-9a-fA-F]{6}[uU]?\b")

def blank(m):
    return re.sub(r"[^\n]", " ", m.group(0))

def strip(src):
    """Comments, strings and characters become spaces; lines stay where they are."""
    return re.sub(r'/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])+\'', blank, src, flags=re.S)

def findings(src):
    raw, out = src.split("\n"), []
    for n, line in enumerate(strip(src).split("\n")):
        if "not a colour" in raw[n]:
            continue
        for rx in (LITERAL, OPAQUE):
            for m in rx.finditer(line):
                before = line[:m.start()].rstrip()
                if before.endswith(("&", "&=", "~", "^")) and not before.endswith("&&"):
                    continue                              # a mask
                if rx is OPAQUE and re.fullmatch(r"0[xX][fF]{8}[uU]?|0[xX][fF]{2}0{6}[uU]?", m.group(0)):
                    continue                              # all ones, or the alpha mask
                out.append((n + 1, m.group(0), raw[n].strip()))
    return out

# Calls that round corners, and which argument is the radius.
ROUND = re.compile(r"\b(gfx_rect_rounded(?:_blend|_outline|_alpha)?|gfx_blit_argb_rounded|ui_panel)\s*\(")
ROUND_ARG = {"ui_panel": 1, "gfx_blit_argb_rounded": 6}

def args(s, i):
    """[(start, end)] of the arguments of a call whose '(' ends at i."""
    out, depth, start = [], 0, i
    for j in range(i, len(s)):
        if s[j] in "([{": depth += 1
        elif s[j] in ")]}":
            if not depth: return out + [(start, j)]
            depth -= 1
        elif s[j] == "," and not depth:
            out.append((start, j)); start = j + 1
    return out

def radii(src):
    """Radii of 5 and up written as numbers. Half the height is a pill, not a radius."""
    raw, m, out = src.split("\n"), strip(src), []
    for x in ROUND.finditer(m):
        a, k = args(m, x.end()), ROUND_ARG.get(x[1], 4)
        if len(a) <= k: continue
        r, h = m[a[k][0]:a[k][1]].strip(), m[a[k-1][0]:a[k-1][1]].strip()
        if r.isdigit() and int(r) >= 5 and not (h.isdigit() and int(h) == 2 * int(r)):
            out.append((m[:a[k][0]].count("\n") + 1, r, raw[m[:x.start()].count("\n")].strip(), a[k]))
    return out

def files():
    for top in ("gui", "apps"):
        for d, subs, names in os.walk(os.path.join(ROOT, top)):
            for f in sorted(names):
                if f.endswith((".c", ".h")):
                    yield os.path.relpath(os.path.join(d, f), ROOT).replace(os.sep, "/")
    yield from KERNEL

def selftest():
    bad = ["u32 c = 0xFF7A59;", "f(0xff7a59u)", "rgb(0xff, 0x7a, 0x59)", "rgb(255,255,255)", "x = 0xFF102030u;", "a && 0x102030"]
    good = ["c & 0xFFFFFF", "c &= 0x00FF00;", "/* #0xFF7A59 0xFF7A59 */ x", 's = "0xFF7A59";', "0x1234567", "0xFFFFFFFFu", "0xFF000000u", "rgb(r, g, b)", "0x100000 /* not a colour */"]
    for s in bad:  assert findings(s), s
    for s in good: assert not findings(s), s
    assert radii("gfx_rect_rounded(x, f(y, 1), w, h, 12, c);") and radii("ui_panel(r, 18, c, 0);")
    assert not radii("gfx_rect_rounded(x, y, w, 24, 12, c); gfx_rect_rounded(x, y, w, h, TK_R(12), c);")

if __name__ == "__main__":
    selftest()
    total = 0
    for p in files():
        if p == HOME or p in ART:
            continue
        with open(os.path.join(ROOT, p), encoding="utf-8", errors="replace", newline="") as f:
            src = f.read().replace("\r\n", "\n")
        hits = findings(src) + [(n, "radius " + r, t) for n, r, t, _ in radii(src)]
        for n, lit, text in hits:
            print(f"{p}:{n}: {lit}   {text[:110]}")
        total += len(hits)
    if total:
        print(f"check-colors: {total} colours or corner radii written down. Colours get a name in {HOME}; radii use TK_R(n) or a TK_R_ name.")
        sys.exit(1)
