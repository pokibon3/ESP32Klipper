#!/usr/bin/env python3
"""pochitron2 business card -> pen plotter G-code, in the layout of the
秋葉原ロボット部 card (mkcard.py).

    python3 tools/card/mkpochi.py gcodes/pochitron2_card.gcode
    python3 tools/card/gcode_preview.py gcodes/pochitron2_card.gcode card.svg

  - logo: the machine from gcodes/pochitron2_v7_assy.gcode (stl2gcd's hidden
    line drawing) at 90 % of the left column, without its title text and
    without the strokes smaller than DOT mm (the holes of the vacuum table,
    screw details); the face on the front panel stays.  Drawn first.
  - title "Pochitron2" in a TrueType font (Avenir Next Heavy Italic from
    macOS), filled: outline and hatching TITLE_HATCH apart
  - catch line in English, as many lines as fit the column
  - QR codes: X (qr_x.svg) and GitHub (qr_github.svg), dark area the size of
    the 秋葉原ロボット部 card's QR codes, hatching 0.13 mm apart; drawn last;
    their URLs across the bottom
  - about 2 minutes on pochitron2
  - POCHI_DOT, POCHI_FONT (path:face), POCHI_TITLE_HATCH, POCHI_QR_HATCH in
    the environment override the defaults, for trying other values

Only the Python standard library is used (ttfont.py reads the font).
"""
import math, re, sys, os
from plotlib import *
import plotlib
plotlib.HATCH = float(os.environ.get('POCHI_QR_HATCH', 0.13))

OUT = sys.argv[1]
SRC = os.path.join(HERE, '..', '..', 'gcodes', 'pochitron2_v7_assy.gcode')
DOT = float(os.environ.get('POCHI_DOT', 2.0))  # strokes smaller than this
                                               # (source mm) are left out
TITLE_Y = 46.0     # source Y above which the drawing's own title is
FACE = (47.3, 51.6, 5.8, 12.4)   # source X, X, Y, Y: the face on the front panel, kept whole

# ---------------------------------------------------------------- logo
def load_gcode(f):
    paths = []; cur = None; pen = False; x = y = 0.
    for l in open(f):
        l = l.split(';')[0].strip()
        if not l: continue
        c = re.match(r'[A-Za-z]+[0-9]*', l).group(0).upper()
        if c in ('M3', 'M03'):
            pen = True; cur = [(x, y)]; paths.append(cur)
        elif c in ('M5', 'M05'):
            pen = False
        elif c in ('G0', 'G1', 'G00', 'G01'):
            m = dict(re.findall(r'([XY])(-?[\d.]+)', l))
            x = float(m.get('X', x)); y = float(m.get('Y', y))
            if pen: cur.append((x, y))
    return [p for p in paths if len(p) > 1]

def bbox(p):
    xs = [q[0] for q in p]; ys = [q[1] for q in p]
    return min(xs), max(xs), min(ys), max(ys)

machine = []
for p in load_gcode(SRC):
    x0, x1, y0, y1 = bbox(p)
    if y0 > TITLE_Y: continue                      # the drawing's title
    face = FACE[0] <= x0 and x1 <= FACE[1] and FACE[2] <= y0 and y1 <= FACE[3]
    if max(x1 - x0, y1 - y0) < DOT and not face:   # dots and specks
        continue
    machine.append(p)
mx0 = min(bbox(p)[0] for p in machine); mx1 = max(bbox(p)[1] for p in machine)
my0 = min(bbox(p)[2] for p in machine); my1 = max(bbox(p)[3] for p in machine)

COL = 33.0                        # the left column (the AKBROBOT logo's width)
LOGO = COL * 0.9
ls = LOGO / (mx1 - mx0)
LOGO_H = (my1 - my0) * ls

# Right column (as on the 秋葉原ロボット部 card)
RX = COL + 1.5; RW = W - RX

# URL lines across the whole width at the bottom
U1, U2 = 'https://x.com/pokibon', 'https://github.com/pokibon3/pochitron2'
ufs = (W - 0.3) / max(latin_width(U1, 1), latin_width(U2, 1))
ub2 = H - 0.25 * ufs              # room for descenders (p, y, g, /)
ub1 = ub2 - 1.45 * ufs
latin(U1, 0, ub1, ufs)
latin(U2, 0, ub2, ufs)

# The machine in the middle of the left column, above the URLs (their
# capitals reach 0.75 ufs above the baseline)
room_h = ub1 - 0.75 * ufs - 1.0
assert LOGO_H <= room_h, (LOGO_H, room_h)
lx = 1.0 + (COL - LOGO) / 2
ly = (room_h - LOGO_H) / 2
part('logo')
for p in machine:
    add([(lx + (q[0] - mx0) * ls, ly + (my1 - q[1]) * ls) for q in p])

# Title: across the column in a TrueType font, filled (outline and hatching)
from ttfont import TTFont
FONT = os.environ.get('POCHI_FONT', '/System/Library/Fonts/Avenir Next.ttc:9')
TITLE_HATCH = float(os.environ.get('POCHI_TITLE_HATCH', 0.3))
fp, _, fface = FONT.rpartition(':')
font = TTFont(fp, int(fface))
TITLE = 'Pochitron2'
tfs = (RW - 0.6) / tt_width(font, TITLE, 1)
top = max(p[1] for ch in TITLE for c in font.contours(ch) for p in c)  # em
tb = 0.3 + top * tfs
tt_text(font, TITLE, RX + 0.3, tb, tfs, TITLE_HATCH)
CATCH_TOP = tb + 1.8

# QR codes and their labels, as low as the URL lines allow.  The dark area
# is the 秋葉原ロボット部 card's (16 mm with a 4-module quiet zone, 29
# modules): 16 * 29 / 37 mm; the X code has fewer modules, so larger ones
QV = 16.0 * 29 / 37
lfs = 3.0
lb = ub1 - 0.75 * ufs - 1.0       # label baseline
qtop = lb - 0.66 * lfs - 0.9 - QV  # top of the dark areas
GAP = (RW - 2 * QV) / 3
qx = (RX + GAP, RX + 2 * GAP + QV)
for svg, x in zip(('qr_x.svg', 'qr_github.svg'), qx):
    n, _ = qr_modules(svg)
    mod = QV / (n - 8)
    qr(svg, x - 4 * mod, qtop - 4 * mod, n * mod)
for label, x in zip(('X', 'GitHub'), qx):
    latin(label, x + (QV - latin_width(label, lfs)) / 2, lb, lfs)

# Catch line: the words in as many lines as make the largest text in the
# room between the title and the QR codes
CATCH = ('A compact, high-speed pen plotter with a Positron 3D-like '
         'CoreXY mechanism.')
PITCH = 1.45                      # line pitch / font size
room = qtop - 1.6 - CATCH_TOP
words = CATCH.split()
def wrap(nlines):
    """Split the words into nlines lines of the most even width."""
    best = None
    def rec(i, left, lines):
        nonlocal best
        if left == 1:
            ls_ = lines + [' '.join(words[i:])]
            w = max(latin_width(t, 1) for t in ls_)
            if best is None or w < best[0]: best = (w, ls_)
            return
        for j in range(i + 1, len(words) - left + 2):
            rec(j, left - 1, lines + [' '.join(words[i:j])])
    rec(0, nlines, [])
    return best
choice = None
for k in range(2, 7):
    w, lines = wrap(k)
    fs = min((RW - 0.3) / w, room / (0.70 + PITCH * (k - 1) + 0.25))
    if choice is None or fs > choice[0]: choice = (fs, lines)
cfs, lines = choice
y = CATCH_TOP + 0.70 * cfs
for t in lines:
    latin(t, RX + 0.3, y, cfs); y += cfs * PITCH

print('logo %.1f x %.1f mm, %d strokes' % (LOGO, LOGO_H, len(machine)))
print('title %s, font sizes: title %.2f mm, catch %.2f (%d lines), labels %.2f, URL %.2f'
      % (font.name(), tfs, cfs, len(lines), lfs, ufs))

write_gcode(OUT, ['; pochitron2 business card: the machine (pochitron2_v7_assy, simplified),',
                  '; title: %s filled, text: Hershey Sans 1-stroke, QR codes' % font.name(),
                  '; (X, GitHub) filled; logo first, QR codes last',
                  '; {bounds}, gaps <=0.2mm joined',
                  '; order: part by part, nearest part next;',
                  ';   a line left to right, 2-opt inside a character'],
            first=('logo',), last=('qr_x.svg', 'qr_github.svg'))
