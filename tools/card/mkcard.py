#!/usr/bin/env python3
"""秋葉原ロボット部の名刺 (AKBROBOT) -> pen plotter G-code.

    python3 tools/card/mkcard.py examples/akbrobot_card.gcode
    python3 tools/card/gcode_preview.py examples/akbrobot_card.gcode card.svg

In the style of klipper.pochitron/gcodes/card_opt.gcode: M3 pen down,
M5 pen up, draw F3000, travel F4000, X 0.7..78.7, gaps <= 0.2 mm joined.

  - logo: outlines of akb_logo.svg (docs/秋葉原ロボット部.svg mirrored back,
    cropped above the text under the circle); the outer ring is one line
  - QR codes: qr_qiita.svg, qr_discord.svg (made with mkqr.c), filled with
    0.1 mm hatching
  - Latin text: Hershey Sans 1-stroke (hershey/, SIL OFL 1.1)
  - Japanese: KanjiVG stroke centre lines (kvg/, CC BY-SA 3.0,
    http://kanjivg.tagaini.net); the title is bold (drawn 7 times)
  - order: part by part (the logo, each line of text, each QR code), the
    nearest part next.  A line of text is drawn whole, its characters left
    to right; inside a character (and the logo, a QR code) nearest
    neighbour + 2-opt.  A comment names each part in the G-code

Only the Python standard library is used.
"""
import math, re, sys, os
from plotlib import *

OUT = sys.argv[1]

# Logo: outlines of the one path, LOGO mm wide at the top left
LOGO = 33.0
s = open(os.path.join(HERE, 'akb_logo.svg')).read()
vb_w, vb_h = 105.61395, 107.0
ls = LOGO / vb_w
lm = mat_mul(translate(1.0, 0), scale(ls, ls))   # 1 mm in from the left
lm = mat_mul(lm, parse_transform('translate(105.61395,0) scale(-1,1)'))
lm = mat_mul(lm, parse_transform('translate(0.05)'))
d = re.search(r'<path\b[^>]*?\sd="([^"]*)"', s, re.S).group(1)
part('logo')
logo = path_polylines(d, seg=0.25)
# The outer ring is two circles 0.3 mm apart: draw only the outer one
def width(pl): return max(q[0] for q in pl) - min(q[0] for q in pl)
inner = sorted(range(len(logo)), key=lambda i: -width(logo[i]))[1]
for i, pl in enumerate(logo):
    if i != inner:
        add(pl, lm)

# Right column
RX = LOGO + 1.5; RW = W - RX
# Title: as big as the column allows, bold (each stroke drawn 7 times,
# 0.2 mm around its centre line)
tfs = (RW - 0.4) / 8
r = 0.2
bold = [(0, 0)] + [(r*math.cos(t*math.pi/3), r*math.sin(t*math.pi/3)) for t in range(6)]
mixed('秋葉原ロボット部', RX, 0, tfs, tfs, bold)
y = tfs + 1.6
# AKBROBOT across the column (cap height about 0.66 fs), drawn twice
afs = min(4.6, (RW - 0.3) / (latin_width('AKBROBOT', 1, 0.24) - 0.24))
y += 0.66 * afs
latin('AKBROBOT', RX, y, afs, track=0.24)
latin('AKBROBOT', RX + 0.12, y, afs, track=0.24)   # the second pass
y += 1.6
ACT_TOP = y

# URL lines across the whole width at the bottom
U1, U2 = 'https://qiita.com/organizations/akb-robot', 'https://discord.com/invite/bqVJS2S'
ufs = (W - 0.3) / max(latin_width(U1, 1), latin_width(U2, 1))
ub2 = H - 0.25 * ufs              # room for descenders (p, y, q, /)
ub1 = ub2 - 1.45 * ufs
latin(U1, 0, ub1, ufs)
latin(U2, 0, ub2, ufs)

# QR codes (16 mm with a 4-module quiet zone) and their labels, as low as
# the URL lines allow
QS = 16.0; GAP = RW - 2 * QS - 4
QZ = QS * 4 / 37                  # quiet zone: blank paper
lfs = 3.0
lb = ub1 - 0.75 * ufs - 1.0       # label baseline
qy = lb - 0.66 * lfs - 0.9 - (QS - QZ)
qx = (RX + 2, RX + 2 + QS + GAP)
qr('qr_qiita.svg', qx[0], qy, QS)
qr('qr_discord.svg', qx[1], qy, QS)
for label, x0 in zip(('Qiita', 'Discord'), qx):
    latin(label, x0 + (QS - latin_width(label, lfs)) / 2, lb, lfs)

# Activity, three lines filling the column between AKBROBOT and the QR codes
LINES = ('STEM、教育、メイカーズや', 'ライフハック、ものづくり', 'ビジネスの活動をしています')
PITCH = 1.25
room = qy + QZ - 1.2 - ACT_TOP
mfs = min(RW / max(mixed_width(t, 1) for t in LINES), room / (1 + PITCH * (len(LINES) - 1)))
y = ACT_TOP
for t in LINES:
    mixed(t, RX, y, mfs, mfs); y += mfs * PITCH

print('activity room %.2f mm, used %.2f mm' % (room, mfs * (1 + PITCH * (len(LINES) - 1))))
print('font sizes: title %.2f mm, AKBROBOT %.2f, activity %.2f, labels %.2f, URL %.2f'
      % (tfs, afs, mfs, lfs, ufs))

write_gcode(OUT, ['; 秋葉原ロボット部 名刺 (AKBROBOT): logo outlines, QR codes filled',
                  '; text: Hershey Sans 1-stroke, Japanese from KanjiVG (CC BY-SA 3.0)',
                  '; {bounds}, gaps <=0.2mm joined',
                  '; order: part by part (logo, each line of text, each QR), nearest part next;',
                  ';   a line left to right, 2-opt inside a character'])
