#!/usr/bin/env python3
"""Draw the OTR-nodal-DK icon at every size macOS asks for.

    python3 mkicon.py [outdir]        -> outdir/OTR-nodal-DK.iconset/*.png

Then, ON THE MAC (iconutil ships with the Command Line Tools; no Xcode):

    iconutil -c icns OTR-nodal-DK.iconset -o OTR-nodal-DK.icns

WHY DRAWN RATHER THAN PAINTED. The icon has to exist at 16px and at 1024px
from one description, and it has to match a panel whose colours are already
fixed. Every colour below is SAMPLED from a real render of the plugin -- the
green of the chassis, the cream of the tolex, the greys of a knob -- so the
icon cannot drift away from the product it stands for the way a hand-made
bitmap would.

THE 16px TEST is what the design is for, not the 1024px one. At 16 pixels this
is three shapes: a pale surround, a dark green field, and a circle with a light
mark on it. Anything finer than that -- lettering, the tolex weave, the chrome
ring's gradient -- is drawn only at the sizes where it survives, and is
deliberately absent below them.
"""
import math
import os
import sys

import cairo

# ---- the product's own colours, sampled from a rendered panel -------------
TOLEX      = (220 / 255, 222 / 255, 217 / 255)
GREEN_HI   = ( 29 / 255,  58 / 255,  44 / 255)
GREEN_LO   = ( 16 / 255,  34 / 255,  25 / 255)
CHROME_LO  = (0.24, 0.24, 0.235)
CHROME_HI  = (0.86, 0.87, 0.85)
POINTER    = (0.97, 0.97, 0.94)

# The macOS iconset: every name Finder and the Dock look for. The @2x files are
# the same drawing at twice the pixels, NOT an upscale -- which is the whole
# reason this is a drawing program and not a resize.
SIZES = [
    ("icon_16x16.png",        16), ("icon_16x16@2x.png",     32),
    ("icon_32x32.png",        32), ("icon_32x32@2x.png",     64),
    ("icon_128x128.png",     128), ("icon_128x128@2x.png",  256),
    ("icon_256x256.png",     256), ("icon_256x256@2x.png",  512),
    ("icon_512x512.png",     512), ("icon_512x512@2x.png", 1024),
]


def rrect(cr, x, y, w, h, r):
    cr.new_sub_path()
    cr.arc(x + w - r, y + r,     r, -math.pi / 2, 0)
    cr.arc(x + w - r, y + h - r, r, 0,             math.pi / 2)
    cr.arc(x + r,     y + h - r, r, math.pi / 2,   math.pi)
    cr.arc(x + r,     y + r,     r, math.pi,       3 * math.pi / 2)
    cr.close_path()


def draw(cr, S):
    """Everything in units of S, so one description serves 16px and 1024px."""
    cr.scale(S, S)
    cr.set_source_rgba(0, 0, 0, 0)
    cr.set_operator(cairo.OPERATOR_SOURCE)
    cr.paint()
    cr.set_operator(cairo.OPERATOR_OVER)

    fine = S >= 128          # detail that does not survive below this

    # ---- the cabinet: a tolex-covered rounded square ----------------------
    # Inset a little, as macOS icons are expected to be -- a shape that runs to
    # the edge looks larger than its neighbours in the Dock, not bolder.
    m, r = 0.055, 0.215
    if fine:
        g = cairo.LinearGradient(0, m, 0, 1 - m)
        g.add_color_stop_rgb(0.0, *[min(1.0, c * 1.03) for c in TOLEX])
        g.add_color_stop_rgb(1.0, *[c * 0.88 for c in TOLEX])
        cr.set_source(g)
    else:
        cr.set_source_rgb(*TOLEX)
    rrect(cr, m, m, 1 - 2 * m, 1 - 2 * m, r)
    cr.fill()

    # ---- the chassis: the green face the controls sit on ------------------
    im, ir = 0.145, 0.115
    g = cairo.LinearGradient(0, im, 0, 1 - im)
    g.add_color_stop_rgb(0.0, *GREEN_HI)
    g.add_color_stop_rgb(1.0, *GREEN_LO)
    cr.set_source(g)
    rrect(cr, im, im, 1 - 2 * im, 1 - 2 * im, ir)
    cr.fill()

    if fine:                         # a hairline lip, as on the real panel
        cr.set_source_rgba(1, 1, 1, 0.10)
        cr.set_line_width(0.006)
        rrect(cr, im, im, 1 - 2 * im, 1 - 2 * im, ir)
        cr.stroke()

    # ---- the knob --------------------------------------------------------
    # One control, centred and large. At 16px this is the only thing that
    # reads, so it is what the icon is actually made of.
    cx, cy = 0.5, 0.5
    kr = 0.245 if fine else 0.225

    if fine:                         # seated shadow
        cr.set_source_rgba(0, 0, 0, 0.45)
        cr.arc(cx + 0.006, cy + 0.016, kr * 1.03, 0, 2 * math.pi)
        cr.fill()

    # Below 128 the knob is deliberately DARKER than the real one. A chrome
    # knob is mostly mid-grey, and mid-grey against a white pointer two pixels
    # wide is not a pointer, it is a smudge -- at 16px the first version read
    # as a plain light disc with no setting at all. Contrast is what survives
    # downsampling; fidelity is not.
    lo = CHROME_LO if fine else tuple(c * 0.55 for c in CHROME_LO)
    hi = CHROME_HI if fine else tuple(c * 0.72 for c in CHROME_HI)
    g = cairo.RadialGradient(cx - kr * 0.35, cy - kr * 0.45, kr * 0.05,
                             cx, cy, kr * 1.25)
    g.add_color_stop_rgb(0.0, *hi)
    g.add_color_stop_rgb(0.45, *[(a + b) / 2 for a, b in zip(hi, lo)])
    g.add_color_stop_rgb(1.0, *lo)
    cr.set_source(g)
    cr.arc(cx, cy, kr, 0, 2 * math.pi)
    cr.fill()

    if fine:                         # chrome rim
        cr.set_source_rgba(1, 1, 1, 0.35)
        cr.set_line_width(0.010)
        cr.arc(cx, cy, kr - 0.005, 0, 2 * math.pi)
        cr.stroke()

    # The pointer. Up and to the left -- a knob at a definite setting reads as
    # a control, where one pointing straight up reads as a dial at rest.
    a = math.radians(-38)
    cr.set_source_rgb(*POINTER)
    # Thicker and running further out at small sizes, for the same reason the
    # knob is darker there: at 16px this line is about two pixels and it is the
    # only thing distinguishing a control from a bead.
    cr.set_line_width(0.044 if fine else 0.085)
    cr.set_line_cap(cairo.LINE_CAP_ROUND)
    r0 = kr * (0.18 if fine else 0.10)
    r1 = kr * (0.80 if fine else 0.86)
    cr.move_to(cx + math.cos(a) * r0, cy + math.sin(a) * r0)
    cr.line_to(cx + math.cos(a) * r1, cy + math.sin(a) * r1)
    cr.stroke()

    # ---- skirt ticks, large sizes only -----------------------------------
    # Below 256 these turn into grey mush around the knob and cost contrast
    # exactly where the pointer needs it.
    if S >= 256:
        cr.set_source_rgba(0.86, 0.89, 0.84, 0.34)
        cr.set_line_width(0.008)
        for k in range(11):
            t = math.radians(-240 + k * 30)
            r0, r1 = kr + 0.035, kr + (0.075 if k % 5 == 0 else 0.058)
            cr.move_to(cx + math.cos(t) * r0, cy + math.sin(t) * r0)
            cr.line_to(cx + math.cos(t) * r1, cy + math.sin(t) * r1)
        cr.stroke()


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "."
    d = os.path.join(out, "OTR-nodal-DK.iconset")
    os.makedirs(d, exist_ok=True)
    for name, S in SIZES:
        surf = cairo.ImageSurface(cairo.FORMAT_ARGB32, S, S)
        cr = cairo.Context(surf)
        draw(cr, S)
        surf.write_to_png(os.path.join(d, name))
    print(f"  {len(SIZES)} pngs -> {d}")
    print(f"  on macOS: iconutil -c icns {d} -o OTR-nodal-DK.icns")


if __name__ == "__main__":
    main()
