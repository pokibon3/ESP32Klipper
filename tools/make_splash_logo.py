#!/usr/bin/env python3
"""Make the start-up screen's "Pochitron2" logo (components/ui/src/
splash_logo.c): the title of the pochitron2 business card, in the same
TrueType font (Avenir Next Heavy Italic from macOS), as LVGL alpha images
(LV_IMG_CF_ALPHA_8BIT) at a few widths.

    python3 tools/make_splash_logo.py [--card-tools ~/src/pochitron2/tools/card]
        [--font '/System/Library/Fonts/Avenir Next.ttc:9']

The glyph outlines are read with ttfont.py from the card tools
(pochitron2/tools/card).  Only the Python standard library is used.

This file may be distributed under the terms of the GNU GPLv3 license.
"""
import argparse
import os
import sys

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(TOP, 'components', 'ui', 'src', 'splash_logo.c')
TITLE = 'Pochitron2'
# Image widths: AtomS3R (128 px), CYD / CoreS3 (320), JC3248W535 (480)
WIDTHS = [('small', 116), ('medium', 280), ('large', 420)]
SS = 4  # sub-rows per pixel row


def outline(font):
    """Closed polylines of the title in em units (y down), advance by
    advance as on the card (tt_text)."""
    polys = []
    x = 0.
    for ch in TITLE:
        for c in font.contours(ch, seg=0.002):
            polys.append([(x + px, -py) for px, py in c])
        x += font.advance(ch)
    return polys


def rasterize(polys, width):
    xs = [p[0] for c in polys for p in c]
    ys = [p[1] for c in polys for p in c]
    x0, x1, y0, y1 = min(xs), max(xs), min(ys), max(ys)
    s = (width - 2) / (x1 - x0)          # 1 px margin left and right
    h = int((y1 - y0) * s + 0.999) + 2
    edges = []
    for c in polys:
        pts = [((px - x0) * s + 1, (py - y0) * s + 1) for px, py in c]
        for a, b in zip(pts, pts[1:] + pts[:1]):
            if a[1] != b[1]:
                edges.append((a, b))
    cov = [[0.] * width for _ in range(h)]
    for row in range(h):
        for k in range(SS):
            y = row + (k + .5) / SS
            xs_ = []
            for a, b in edges:
                if (a[1] <= y) != (b[1] <= y):
                    t = (y - a[1]) / (b[1] - a[1])
                    xs_.append((a[0] + t * (b[0] - a[0]),
                                1 if b[1] > a[1] else -1))
            xs_.sort()
            wind = 0
            for i in range(len(xs_) - 1):
                wind += xs_[i][1]
                if not wind:
                    continue
                l, r = xs_[i][0], xs_[i + 1][0]
                # exact horizontal coverage of [l, r] in each pixel
                for px in range(max(0, int(l)), min(width, int(r) + 1)):
                    o = min(r, px + 1) - max(l, px)
                    if o > 0:
                        cov[row][px] += o / SS
    return width, h, [[min(255, int(v * 255 + .5)) for v in r] for r in cov]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--card-tools',
                    default=os.path.expanduser('~/src/pochitron2/tools/card'))
    ap.add_argument('--font',
                    default='/System/Library/Fonts/Avenir Next.ttc:9')
    a = ap.parse_args()
    sys.path.insert(0, a.card_tools)
    from ttfont import TTFont
    path, _, face = a.font.rpartition(':')
    font = TTFont(path, int(face))
    polys = outline(font)
    out = ['// "%s" in %s (the pochitron2 business card\'s title), made'
           % (TITLE, font.name() if hasattr(font, 'name') else path),
           '// by tools/make_splash_logo.py: LVGL alpha images, do not edit.',
           '//',
           '// This file may be distributed under the terms of the GNU GPLv3'
           ' license.', '', '#include "lvgl.h"', '']
    for name, width in WIDTHS:
        w, h, px = rasterize(polys, width)
        out.append('static const uint8_t logo_%s_px[%d] = {' % (name, w * h))
        flat = [v for r in px for v in r]
        for i in range(0, len(flat), 16):
            out.append('    ' + ', '.join('%d' % v for v in flat[i:i + 16])
                       + ',')
        out.append('};')
        out.append('const lv_img_dsc_t splash_logo_%s = {' % name)
        out.append('    .header = {.cf = LV_IMG_CF_ALPHA_8BIT, .always_zero'
                   ' = 0, .reserved = 0, .w = %d, .h = %d},' % (w, h))
        out.append('    .data_size = %d,' % (w * h))
        out.append('    .data = logo_%s_px,' % name)
        out.append('};')
        out.append('')
        print('%s: %d x %d' % (name, w, h))
    with open(OUT, 'w') as f:
        f.write('\n'.join(out))
    print('wrote', OUT)


if __name__ == '__main__':
    main()
