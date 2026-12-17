#!/usr/bin/env python3
"""The Christmas card for the pen plotter, traced from an ink illustration.

    python3 tools/card/mkxmas.py klipper.pochitron/gcodes/xmas_card.gcode [preview.png]

Needs numpy, opencv-python-headless and scikit-image (pip install them in
a venv); the rest is plotlib.py, like mkcard.py.

  - xmas_source.jpeg: the illustration (a tree, presents, a cottage, a
    rabbit, a robot with a lantern, "Merry Christmas"), cropped to what is
    drawn and spread over the whole card
  - the robot and its lantern are replaced by Stack-chan, the polylines of
    klipper.pochitron/gcodes/Stackchan.gcode
  - Stack-chan's Santa hat, snowflakes, sparkles and snow in the empty
    sky, drawn by the pen
  - the QR code of https://x.com/pokibon (qr_x.svg) at the bottom right, as
    big as the QR codes on the business card, and @pokibon

Tracing, faithful to the drawing, shading and all: ink is thinned to its
centre line (one stroke per line, not the two edges of it), cut into
polylines at the junctions and joined again where one carries on another;
only duplicates (a polyline lying along one already drawn) are left out.
The preview PNG is drawn at the pen's width (PEN).
"""
import math, os, re, sys
import numpy as np, cv2
from skimage.morphology import skeletonize
from plotlib import *

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = sys.argv[1]
PREVIEW = sys.argv[2] if len(sys.argv) > 2 else None

PEN = 0.3          # mm, the width the preview draws
GAP = 0.06         # mm: a line this close along one drawn is a duplicate
TREE_INK = 70     # in the tree only ink darker than this is drawn: the
                   # dark needles that shape the branches stay, the faint
                   # pencil goes (fewer lines, a shorter plot)
# baubles and stars on the tree (source pixels: x, y, r)
ORNAMENTS = ((523, 551, 26), (673, 727, 20), (314, 640, 20), (223, 920, 30), (810, 1153, 30),
             (774, 1020, 28), (547, 760, 22), (154, 1116, 30), (743, 1193, 24),
             (282, 1105, 26), (713, 868, 26))
# the big tree's branches (source pixels)
TREE = np.array([(470, 330), (560, 420), (640, 560), (700, 700), (780, 860), (820, 1000),
                 (850, 1180), (820, 1280), (600, 1320), (400, 1330), (150, 1300), (80, 1230),
                 (90, 1080), (140, 900), (220, 760), (300, 600), (380, 430)], np.int32)
INK = 200          # grey level below which the illustration may be ink
DARK = 80         # outside the tree only ink darker than this is drawn
SIMPLIFY = 0.05    # mm: how far a simplified polyline may stray
SMOOTH = 3         # traced points averaged over this many either side
MIN_LEN = 0.5     # mm: shorter polylines are left out
KEEP = 0.6         # a polyline is drawn whole if this much of it is clear

# ------------------------------------------------------------- the picture
src = cv2.imread(os.path.join(HERE, 'xmas_source.jpeg'), cv2.IMREAD_GRAYSCALE)
# what is drawn: x 32..2352, y 82..1596; as high as the card, centred
X0, Y0, X1, Y1 = 32, 82, 2352, 1596
S = H / (Y1 - Y0)                     # mm per pixel
OX = (W - (X1 - X0) * S) / 2
def mm_px(x, y): return ((x - OX) / S + X0, y / S + Y0)

canvas = src.copy()

# Rub out the robot and its lantern (and the light around it)
robot = np.array([(1020, 1060), (1100, 1060), (1150, 1005), (1200, 900), (1510, 900),
                  (1510, 1100), (1450, 1110), (1450, 1395), (1100, 1395),
                  (1020, 1300)], np.int32)
cv2.fillPoly(canvas, [robot], 255)

# Stack-chan from Stackchan.gcode (mm, y up): its lines only
def gcode_polylines(f):
    x = y = 0.; pen = False; out = []; cur = None
    for l in open(f):
        l = l.split(';')[0].strip()
        if not l: continue
        c = l.split()[0].upper()
        if c in ('M3', 'M03'): pen = True; cur = None
        elif c == 'M5': pen = False; cur = None
        elif c in ('G0', 'G00', 'G1', 'G01'):
            mx = re.search(r'X(-?[\d.]+)', l); my = re.search(r'Y(-?[\d.]+)', l)
            nx = float(mx.group(1)) if mx else x; ny = float(my.group(1)) if my else y
            if pen and c in ('G1', 'G01'):
                if cur is None: cur = [(x, y)]; out.append(cur)
                cur.append((nx, ny))
            else:
                cur = None
            x, y = nx, ny
    return out

STACKCHAN = os.path.join(HERE, '..', '..', 'klipper.pochitron', 'gcodes', 'Stackchan.gcode')
sc = [pl for pl in gcode_polylines(STACKCHAN)
      if all(16.8 <= x <= 36.3 and 3.5 <= y <= 22.7 and not (x > 34.3 and y > 18.7)
             for x, y in pl)]
# Where the robot stood: feet at y 1385, centred on x 1265, SCW mm wide
SCW = 11.5
sx0, sx1 = min(x for pl in sc for x, y in pl), max(x for pl in sc for x, y in pl)
sy0 = min(y for pl in sc for x, y in pl)
k = SCW / (sx1 - sx0) / S               # Stack-chan mm -> pixels
def sc_px(p):
    return (1265 + (p[0] - (sx0 + sx1) / 2) * k, 1385 - (p[1] - sy0) * k)
# Stack-chan's Santa hat (drawn by the pen, below): sits on the top edge
# of the box, tl -> tr, in layout mm; u along the edge, v up from it
def px2mm(p): return (OX + (p[0] - X0) * S, (p[1] - Y0) * S)
tl, tr = np.array(px2mm(sc_px((19.6, 22.3)))), np.array(px2mm(sc_px((35.4, 18.4))))
ed = tr - tl; up = np.array([ed[1], -ed[0]])
def hat_pt(u, v): return tuple(tl + u * ed + v * up)
def quad(p0, p1, p2, n=20):
    return [((1-t)**2*p0[0] + 2*(1-t)*t*p1[0] + t*t*p2[0],
             (1-t)**2*p0[1] + 2*(1-t)*t*p1[1] + t*t*p2[1]) for t in (i / n for i in range(n + 1))]
def ring(cx, cy, r, bumps=0, depth=0.0, n=72):
    return [(cx + (r + depth * math.cos(bumps * 2 * math.pi * i / n)) * math.cos(2 * math.pi * i / n),
             cy + (r + depth * math.cos(bumps * 2 * math.pi * i / n)) * math.sin(2 * math.pi * i / n))
            for i in range(n + 1)]
# in (u, v): the brim a fluffy band, the body flopping over to the right,
# the pompom at its tip
def bumpy(u0, u1, v, amp, n):         # a fluffy edge: arcs bulging out
    pts = []
    for i in range(n * 6 + 1):
        t = i / (n * 6)
        pts.append((u0 + (u1 - u0) * t, v + amp * abs(math.sin(math.pi * n * t))))
    return pts
BRIM_UV = (bumpy(-0.05, 1.05, -0.04, -0.025, 9) + [(1.08, 0.065)] +
           bumpy(1.05, -0.05, 0.17, 0.025, 9) + [(-0.08, 0.065), (-0.05, -0.04)])
BODY_UV = (quad((0.06, 0.17), (0.18, 0.50), (0.55, 0.52)) +
           quad((0.55, 0.52), (1.02, 0.54), (1.17, 0.10))[1:] +
           quad((1.17, 0.10), (0.98, 0.30), (0.92, 0.17))[1:])
POM = (1.18, 0.02, 0.11)
brim = [hat_pt(u, v) for u, v in BRIM_UV]
body = [hat_pt(u, v) for u, v in BODY_UV]
pc = hat_pt(POM[0], POM[1]); pr = POM[2] * float(np.linalg.norm(up))
pom = ring(pc[0], pc[1], pr, 16, 0.07 * pr, 160)
def mm2px(p): return ((p[0] - OX) / S + X0, p[1] / S + Y0)
hat_cover = np.zeros(canvas.shape, np.uint8)        # what the hat hides
for poly in (brim, body + [body[0]], pom):
    cv2.fillPoly(hat_cover, [np.array([mm2px(p) for p in poly], np.int32)], 255)
sc_layer = np.full_like(canvas, 255)
for pl in sc:
    cv2.polylines(sc_layer, [np.array([sc_px(p) for p in pl], np.int32)], False, 0, 4,
                  cv2.LINE_AA)
np.minimum(canvas, sc_layer, out=canvas)
canvas[hat_cover > 0] = 255

# Snowflakes, sparkles and snow in the empty sky (layout mm), by the pen
FLAKES = ((5.3, 5.6, 2.0, 10), (27.0, 3.4, 1.6, 0), (34.5, 10.6, 1.8, 20),
          (45.0, 6.0, 1.5, 5), (61.5, 28.2, 1.9, 15), (56.5, 33.0, 1.4, 0),
          (57.5, 42.0, 1.6, 25), (2.6, 29.0, 1.3, 0))
SPARKS = ((20.5, 1.6, 0.9), (40.5, 2.2, 1.1), (31.0, 14.6, 0.8), (12.0, 9.0, 0.8),
          (66.5, 25.0, 1.0), (52.5, 27.5, 0.8), (60.5, 37.5, 0.9))
SNOW = ((9.5, 2.0), (16.5, 5.5), (24.0, 8.0), (30.0, 6.5), (38.5, 7.0), (42.0, 12.5),
        (49.0, 3.0), (2.0, 12.0), (8.0, 15.0), (59.0, 30.5), (64.0, 31.5), (54.5, 38.5),
        (62.5, 40.5), (54.0, 31.0), (36.5, 18.0), (1.5, 22.0))
def clear(cx, cy, r):           # the picture stays clear of a snowflake
    a = mm2px((cx, cy))
    cv2.circle(canvas, (int(a[0]), int(a[1])), int(r / S), 255, -1)
for x, y, r, _ in FLAKES: clear(x, y, r + 0.3)
for x, y, r in SPARKS: clear(x, y, r + 0.2)

# The QR code at the bottom right: the dark modules as big as on the
# business card (29 modules in 16 mm, less the quiet zone)
QV = 16.0 * 29 / 37
n, _ = qr_modules('qr_x.svg')
mod = QV / (n - 8)
lfs = 2.9
qx = W - 1.2 - (n - 4) * mod
qy = H - 1.0 - 0.66 * lfs - 0.7 - (n - 4) * mod
a = mm_px(qx + 2 * mod, qy + 2 * mod)     # the picture stays clear of it
cv2.rectangle(canvas, (int(a[0]), int(a[1])), (canvas.shape[1], canvas.shape[0]), 255, -1)

# ------------------------------------------------------------- tracing
# At twice the size, ink is what is darker than around it (and not near
# white): close strokes of shading stay apart, beads stay rings
UP = 2
crop = cv2.resize(canvas[Y0:Y1, X0:X1], None, fx=UP, fy=UP, interpolation=cv2.INTER_CUBIC)
ink = cv2.adaptiveThreshold(crop, 255, cv2.ADAPTIVE_THRESH_GAUSSIAN_C, cv2.THRESH_BINARY_INV,
                            21, 12) > 0
ink &= crop < INK
# The tree: only its dark ink, but all of the garland's beads and the
# baubles (found as circles in the source)
tmask = np.zeros(crop.shape, np.uint8)
cv2.fillPoly(tmask, [((TREE - (X0, Y0)) * UP).astype(np.int32)], 1)
c = cv2.HoughCircles(cv2.GaussianBlur(src, (3, 3), 0), cv2.HOUGH_GRADIENT, dp=1, minDist=9,
                     param1=120, param2=14, minRadius=5, maxRadius=9)
for x, y, r in ([] if c is None else c[0]):
    cv2.circle(tmask, (int((x - X0) * UP), int((y - Y0) * UP)), int((r + 3) * UP), 0, -1)
for x, y, r in ORNAMENTS:
    cv2.circle(tmask, (int((x - X0) * UP), int((y - Y0) * UP)), int(r * UP), 0, -1)
ink &= ~((tmask > 0) & (crop >= TREE_INK))
# elsewhere only the ink darker than DARK; the beads and baubles as well
keep_all = np.zeros(crop.shape, np.uint8)
cv2.fillPoly(keep_all, [((TREE - (X0, Y0)) * UP).astype(np.int32)], 1)
keep_all[tmask > 0] = 0         # keep_all: the beads and baubles
ink &= ~((keep_all == 0) & (tmask == 0) & (crop >= DARK))
nlab, lab, stats, _ = cv2.connectedComponentsWithStats(ink.astype(np.uint8), connectivity=8)
ink &= (stats[:, cv2.CC_STAT_AREA] > 30)[lab]          # specks
sk = skeletonize(ink)
S2 = S / UP                     # mm per traced pixel

def trace(sk):
    """Skeleton pixels -> polylines (x, y), cut at the junctions."""
    pts = set(zip(*np.nonzero(sk)))
    N8 = [(-1, -1), (-1, 0), (-1, 1), (0, -1), (0, 1), (1, -1), (1, 0), (1, 1)]
    nbs = {p: [(p[0] + a, p[1] + b) for a, b in N8 if (p[0] + a, p[1] + b) in pts]
           for p in pts}
    used = set(); lines = []
    def walk(a, b):
        line = [a, b]; used.add((a, b)); used.add((b, a))
        prev, cur = a, b
        while len(nbs[cur]) == 2:
            nxt = [q for q in nbs[cur] if q != prev and (cur, q) not in used]
            if not nxt: break
            prev, cur = cur, nxt[0]
            used.add((prev, cur)); used.add((cur, prev)); line.append(cur)
        return line
    for first in (True, False):          # from ends and junctions, then loops
        for p in pts:
            if first and len(nbs[p]) == 2: continue
            for q in nbs[p]:
                if (p, q) not in used:
                    lines.append(walk(p, q))
    return [[(c, r) for r, c in l] for l in lines]

def plen(l): return sum(math.dist(a, b) for a, b in zip(l, l[1:]))

def join(lines, reach=4.0, look=8, max_turn=40):
    """Join polylines end to end where one carries on the other (ends
    within reach px, turning less than max_turn degrees): the pieces a
    skeleton is cut into where shading crosses a line."""
    def end_dir(l, at_end):
        pts = l[::-1] if at_end else l
        a, b = pts[0], pts[min(look, len(pts) - 1)]
        return math.atan2(a[1] - b[1], a[0] - b[0])   # pointing out of the end
    lines = [list(l) for l in lines]
    alive = [True] * len(lines)
    grid = {}
    def cell(p): return (int(p[0] // reach), int(p[1] // reach))
    for i, l in enumerate(lines):
        for e in (0, 1):
            grid.setdefault(cell(l[-1] if e else l[0]), []).append((i, e))
    cands = []
    for i, l in enumerate(lines):
        if len(l) < 3: continue
        for e in (0, 1):
            p = l[-1] if e else l[0]
            cx, cy = cell(p)
            for gx in (cx - 1, cx, cx + 1):
                for gy in (cy - 1, cy, cy + 1):
                    for j, f in grid.get((gx, gy), ()):
                        if j <= i or len(lines[j]) < 3: continue
                        q = lines[j][-1] if f else lines[j][0]
                        if math.dist(p, q) > reach: continue
                        a = end_dir(l, e); b = end_dir(lines[j], f)
                        turn = abs((a - b + math.pi) % (2 * math.pi) - math.pi)
                        turn = 180 - math.degrees(turn)
                        if turn < max_turn:
                            cands.append((turn, i, e, j, f))
    cands.sort()
    # union of chains: each end joins at most once
    owner = list(range(len(lines)))          # which chain a line now is in
    def find(i):
        while owner[i] != i:
            owner[i] = owner[owner[i]]; i = owner[i]
        return i
    used = set()
    link = {}
    for turn, i, e, j, f in cands:
        if (i, e) in used or (j, f) in used: continue
        if find(i) == find(j): continue      # no loops
        used.add((i, e)); used.add((j, f))
        link[(i, e)] = (j, f); link[(j, f)] = (i, e)
        owner[find(i)] = find(j)
    out = []; seen = set()
    for i in range(len(lines)):
        if i in seen: continue
        # walk to one end of the chain
        cur, e = i, 0
        while (cur, e) in link:
            j, f = link[(cur, e)]
            cur, e = j, 1 - f
            if cur == i: break
        # cur's end e is free: walk the other way collecting
        chain = []; nxt = (cur, 1 - e) if False else None
        c, entry = cur, e
        while True:
            seen.add(c)
            l = lines[c] if entry == 0 else lines[c][::-1]
            chain += l if not chain else l[1:]
            ex = 1 - entry
            if (c, ex) not in link: break
            c, entry = link[(c, ex)]
        out.append(chain)
    return out

# short ones are left out, but not the beads and baubles (keep_all)
lines = [l for l in join(trace(sk), reach=6, look=12)
         if plen(l) * S2 >= MIN_LEN or
         (plen(l) * S2 >= 0.15 and keep_all[int(l[len(l) // 2][1]), int(l[len(l) // 2][0])])]

# Longest first; a polyline mostly within GAP of the lines already drawn
# is left out, the others are drawn whole (cut ones would look dashed)
gap = GAP / S2
occ = np.zeros(sk.shape, np.uint8)
kept = []
for l in sorted(lines, key=plen, reverse=True):
    free = sum(occ[int(y), int(x)] == 0 for x, y in l) / len(l)
    if free >= KEEP:
        kept.append(l)
        cv2.polylines(occ, [np.array(l, np.int32)], False, 1, int(2 * gap) | 1)

def smooth(pl, k=SMOOTH):
    """Average each point with k on either side (the ends stay): takes out
    the pixel steps, so the lines are rounder and need fewer points."""
    if k == 0 or len(pl) < 3: return pl
    closed = math.dist(pl[0], pl[-1]) < 1.5 * S2
    n = len(pl); out = []
    for i in range(n):
        if closed:
            idx = [(i + j) % (n - 1) for j in range(-k, k + 1)]
        else:
            if i == 0 or i == n - 1: out.append(pl[i]); continue
            r = min(k, i, n - 1 - i); idx = range(i - r, i + r + 1)
        xs = [pl[j][0] for j in idx]; ys = [pl[j][1] for j in idx]
        out.append((sum(xs) / len(xs), sum(ys) / len(ys)))
    if closed: out[-1] = out[0]
    return out

# ------------------------------------------------------------- the strokes
# Parts are tiles of the card, so the pen works through it area by area
TILE = 6.0
tiles = {}
for run in kept:
    pl = rdp(smooth([(OX + x * S2, y * S2) for x, y in run]), SIMPLIFY)
    c = pl[len(pl) // 2]
    tiles.setdefault((int(c[1] // TILE), int(c[0] // TILE)), []).append(pl)
for key in sorted(tiles):
    part('picture %d,%d' % key)
    for pl in tiles[key]:
        add(pl)

# Stack-chan's hat: outlines, shading down its right side, the pompom
part('Santa hat')
add(brim); add(body)
add(pom); add(ring(pc[0], pc[1], pr * 0.45, 0, 0, 36))
for k in range(4):              # shading: folds down the right side
    t = k / 3
    add([hat_pt(u, v) for u, v in quad((0.62 + 0.09 * t, 0.20), (0.80 + 0.06 * t, 0.36),
                                        (1.0 + 0.08 * t, 0.30 - 0.12 * t), 12)])

def snowflake(cx, cy, R, rot):
    part('snowflake')
    for k in range(6):
        a = math.radians(rot + 60 * k); ux, uy = math.cos(a), math.sin(a)
        add([(cx, cy), (cx + R * ux, cy + R * uy)])
        for f, l in ((0.6, 0.32),):
            bx, by = cx + f * R * ux, cy + f * R * uy
            for sg in (-1, 1):
                b = a + sg * math.radians(45)
                add([(bx, by), (bx + l * R * math.cos(b), by + l * R * math.sin(b))])
def sparkle(cx, cy, r):
    part('sparkle')
    pts = []
    for i in range(9):
        a = math.radians(90 * (i // 2)) if i % 2 == 0 else math.radians(90 * (i // 2) + 45)
        rr = r if i % 2 == 0 else r * 0.25
        pts.append((cx + rr * math.cos(a), cy + rr * math.sin(a)))
    add(pts)
for x, y, r, rot in FLAKES: snowflake(x, y, r, rot)
for x, y, r in SPARKS: sparkle(x, y, r)
part('snow')
for x, y in SNOW:
    for r in (0.25, 0.13):
        add(ring(x, y, r, 0, 0, 16))

qr('qr_x.svg', qx, qy, n * mod)     # filled like the business card's
lab = '@pokibon'
latin(lab, qx + (n * mod - latin_width(lab, lfs)) / 2, qy + (n - 4) * mod + 0.7 + 0.66 * lfs, lfs)

print('QR: %d modules of %.3f mm, %.2f mm wide; %d strokes from the picture'
      % (n - 8, mod, QV, len(kept)))
write_gcode(OUT, ['; Christmas card traced from an ink illustration: tree, presents,',
                  '; cottage, rabbit, Stack-chan in a Santa hat, Merry Christmas,',
                  '; QR code of https://x.com/pokibon',
                  '; {bounds}, gaps <=0.2mm joined',
                  '; order: tile by tile, nearest next; 2-opt inside a tile'],
            compact=True)

if PREVIEW:                     # the strokes at the pen's width, 20 px/mm
    Z = 20
    img = np.full((int(56 * Z), int(80 * Z)), 255, np.uint8)
    x = y = 0.; pen = False
    for l in open(OUT):
        l = l.split(';')[0].strip()
        if not l: continue
        c = l.split()[0]
        if c == 'M3': pen = True
        elif c == 'M5': pen = False
        elif c in ('G1', 'G00'):
            mx = re.search(r'X(-?[\d.]+)', l); my = re.search(r'Y(-?[\d.]+)', l)
            nx = float(mx.group(1)) if mx else x; ny = float(my.group(1)) if my else y
            if pen and c == 'G1':
                cv2.line(img, (int(x * Z), int((56 - y) * Z)), (int(nx * Z), int((56 - ny) * Z)),
                         0, max(1, int(PEN * Z)), cv2.LINE_AA)
            x, y = nx, ny
    cv2.imwrite(PREVIEW, img)

