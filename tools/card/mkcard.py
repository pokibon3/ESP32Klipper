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

HERE = os.path.dirname(os.path.abspath(__file__))
HERSHEY = os.path.join(HERE, 'hershey', 'HersheySans1.svg')
OUT = sys.argv[1]

# ---------------------------------------------------------------- geometry
def mat_mul(a, b):
    return (a[0]*b[0] + a[2]*b[1], a[1]*b[0] + a[3]*b[1],
            a[0]*b[2] + a[2]*b[3], a[1]*b[2] + a[3]*b[3],
            a[0]*b[4] + a[2]*b[5] + a[4], a[1]*b[4] + a[3]*b[5] + a[5])

def apply(m, p):
    return (m[0]*p[0] + m[2]*p[1] + m[4], m[1]*p[0] + m[3]*p[1] + m[5])

I = (1, 0, 0, 1, 0, 0)
def translate(x, y): return (1, 0, 0, 1, x, y)
def scale(sx, sy): return (sx, 0, 0, sy, 0, 0)

def parse_transform(t):
    m = I
    for name, args in re.findall(r'(\w+)\s*\(([^)]*)\)', t or ''):
        v = [float(x) for x in re.split(r'[\s,]+', args.strip()) if x]
        if name == 'translate':
            m = mat_mul(m, translate(v[0], v[1] if len(v) > 1 else 0))
        elif name == 'scale':
            m = mat_mul(m, scale(v[0], v[1] if len(v) > 1 else v[0]))
        elif name == 'matrix':
            m = mat_mul(m, tuple(v))
    return m

def bez(p0, p1, p2, p3, n):
    out = []
    for i in range(1, n + 1):
        t = i / n; u = 1 - t
        out.append((u*u*u*p0[0] + 3*u*u*t*p1[0] + 3*u*t*t*p2[0] + t*t*t*p3[0],
                    u*u*u*p0[1] + 3*u*u*t*p1[1] + 3*u*t*t*p2[1] + t*t*t*p3[1]))
    return out

def path_polylines(d, seg=0.4):
    """SVG path data -> list of polylines (user units); seg = max chord."""
    toks = re.findall(r'[MmLlHhVvCcSsQqZz]|-?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?', d)
    i = 0; cmd = None; cur = (0., 0.); start = cur; last_c = None
    lines = []; pl = None
    def num():
        nonlocal i
        v = float(toks[i]); i += 1; return v
    while i < len(toks):
        if re.match(r'[A-Za-z]', toks[i]):
            cmd = toks[i]; i += 1
            if cmd in 'Zz':
                if pl: pl.append(start)
                cur = start; pl = None; last_c = None
                continue
        rel = cmd.islower(); c = cmd.upper()
        ox, oy = (cur if rel else (0., 0.))
        if c == 'M':
            cur = (ox + num(), oy + num()); start = cur
            pl = [cur]; lines.append(pl)
            cmd = 'l' if rel else 'L'; last_c = None
        elif c in 'LHV':
            if c == 'L': p = (ox + num(), oy + num())
            elif c == 'H': p = ((ox if rel else 0) + num(), cur[1])
            else: p = (cur[0], (oy if rel else 0) + num())
            if pl is None: pl = [cur]; lines.append(pl)
            pl.append(p); cur = p; last_c = None
        elif c in 'CS':
            if c == 'C':
                p1 = (ox + num(), oy + num())
            else:
                p1 = (2*cur[0] - last_c[0], 2*cur[1] - last_c[1]) if last_c else cur
            p2 = (ox + num(), oy + num()); p3 = (ox + num(), oy + num())
            L = (math.dist(cur, p1) + math.dist(p1, p2) + math.dist(p2, p3))
            if pl is None: pl = [cur]; lines.append(pl)
            pl.extend(bez(cur, p1, p2, p3, max(2, int(L / seg) + 1)))
            last_c = p2; cur = p3
        elif c == 'Q':
            q = (ox + num(), oy + num()); p3 = (ox + num(), oy + num())
            p1 = (cur[0] + 2/3*(q[0]-cur[0]), cur[1] + 2/3*(q[1]-cur[1]))
            p2 = (p3[0] + 2/3*(q[0]-p3[0]), p3[1] + 2/3*(q[1]-p3[1]))
            if pl is None: pl = [cur]; lines.append(pl)
            pl.extend(bez(cur, p1, p2, p3, 8)); cur = p3; last_c = None
    return [l for l in lines if len(l) > 1]

# ------------------------------------------------------------- the layout
# Everything below is in mm, y down from the top of the drawing area,
# which is X 0.7..78.7 (78 wide) and Y 53.35 down to 3.0 (50.35 high).
W, H = 78.0, 50.35
def to_mm(p):
    return (0.7 + p[0], 53.35 - p[1])

strokes = []      # polylines in layout mm
groups = []       # (part, character) of each: a part is the logo, one
GROUP = [0, 0]    # line of text or one QR code; characters of a line in order
LABEL = {}
def part(label):
    """Start a new part: each part is drawn whole before the next."""
    GROUP[0] += 1; GROUP[1] = 0; LABEL[GROUP[0]] = label
def char():
    """Next character of the line (drawn after the one before)."""
    GROUP[1] += 1
def add(pl, m=I):
    strokes.append([apply(m, p) for p in pl]); groups.append(tuple(GROUP))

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

# Hershey Sans 1-stroke (units 1000/em, baseline 0, y up)
hs = open(HERSHEY).read()
glyphs = {}
for m in re.finditer(r'<glyph\b([^>]*)/?>', hs):
    a = m.group(1)
    u = re.search(r'unicode="([^"]*)"', a)
    if not u: continue
    ch = u.group(1).replace('&#x22;', '"').replace('&amp;', '&') \
                   .replace('&lt;', '<').replace('&gt;', '>').replace('&#x27;', "'")
    adv = float(re.search(r'horiz-adv-x="([^"]*)"', a).group(1))
    dd = re.search(r'\sd="([^"]*)"', a)
    glyphs[ch] = (adv, path_polylines(dd.group(1)) if dd else [])

def latin_width(text, fs, track=0.):
    return sum(glyphs[c][0] for c in text) / 1000 * fs + track * fs * len(text)

def latin(text, x, base, fs, track=0., line=True):
    """Draw text (a line of its own unless line is False); returns the x
    after it."""
    if line:
        part(text)
    for c in text:
        adv, pls = glyphs[c]
        char()
        m = mat_mul(translate(x, base), scale(fs / 1000, -fs / 1000))
        for pl in pls:
            add(pl, m)
        x += adv / 1000 * fs + track * fs
    return x

# KanjiVG (109 units square, y down): stroke centrelines
KVG = os.path.join(HERE, 'kvg')
BOLD = [(0, 0)]
def kanji(ch, x, top, fs, bold=None):
    char()
    if ch == '、':   # ideographic comma: one short stroke
        add([(x + 0.14*fs, top + 0.72*fs), (x + 0.30*fs, top + 0.88*fs)])
        return x + fs
    k = open(os.path.join(KVG, '%05x.svg' % ord(ch))).read()
    g = mat_mul(translate(x, top), scale(fs / 109, fs / 109))
    for dd in re.findall(r'<path\b[^>]*?\sd="(M[^"]*)"', k):
        for pl in path_polylines(dd, seg=1.5):
            for ox, oy in (bold or BOLD):
                add(pl, mat_mul(translate(ox, oy), g))
    return x + fs

def mixed_width(text, fs):
    w = 0.; run = ''
    for ch in text + '\0':
        if ch != '\0' and ord(ch) < 128:
            run += ch; continue
        if run: w += latin_width(run, fs * 0.92); run = ''
        if ch != '\0': w += fs
    return w

def mixed(text, x, line_top, fs, lh, bold=None):
    """One line of Japanese with Latin runs (CSS line box at line_top)."""
    part(text)
    top = line_top + (lh - fs) / 2
    base = top + 0.80 * fs
    run = ''
    for ch in text + '\0':
        if ch != '\0' and ord(ch) < 128:
            run += ch; continue
        if run:
            x = latin(run, x, base, fs * 0.92, line=False); run = ''
        if ch != '\0':
            x = kanji(ch, x, top, fs, bold)
    return x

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

# QR codes: filled with horizontal hatching 0.1 mm apart
HATCH = 0.1
def qr_modules(svg):
    q = open(os.path.join(HERE, svg)).read()
    n = int(re.search(r'viewBox="0 0 (\d+)', q).group(1))
    dark = {(int(a), int(b)) for a, b in re.findall(r'M(\d+) (\d+)h1v1h-1z', q)}
    return n, dark

def qr(svg, x0, y0, size):
    part(svg)
    n, dark = qr_modules(svg)
    m = size / n
    yy = y0 + HATCH / 2
    while yy < y0 + size:
        row = int((yy - y0) / m)
        col = 0
        while col < n:
            if (col, row) in dark:
                c0 = col
                while col < n and (col, row) in dark: col += 1
                add([(x0 + c0*m + HATCH/2, yy), (x0 + col*m - HATCH/2, yy)])
            else:
                col += 1
        yy += HATCH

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

# ------------------------------------------------------- order and G-code
paths = [[to_mm(p) for p in pl] for pl in strokes]
keep = [i for i, pl in enumerate(paths) if len(pl) > 1]
groups = [groups[i] for i in keep]; paths = [paths[i] for i in keep]
def rdp(pts, eps=0.02):
    """Drop points closer than eps mm to the line (Douglas-Peucker)."""
    if len(pts) < 3: return pts
    a, b = pts[0], pts[-1]
    dx, dy = b[0]-a[0], b[1]-a[1]; L = math.hypot(dx, dy)
    best, bi = -1, 0
    for i in range(1, len(pts)-1):
        q = pts[i]
        d = (abs(dx*(a[1]-q[1]) - dy*(a[0]-q[0])) / L) if L > 1e-9 else math.dist(a, q)
        if d > best: best, bi = d, i
    if best <= eps: return [a, b]
    return rdp(pts[:bi+1], eps)[:-1] + rdp(pts[bi:], eps)
import sys as _s; _s.setrecursionlimit(10000)
paths = [rdp(p) for p in paths]
# Order: part by part (the logo, each character, each QR code).  The next
# part is the one nearest the pen; inside a part, nearest neighbour then
# 2-opt (reversing a run of paths also reverses each path).
def dist(a, b): return math.hypot(a[0]-b[0], a[1]-b[1])

def tour(pp, start):
    """pp: polylines of one part.  Returns [(index, reversed)], end point."""
    CELL = 2.0
    grid = {}
    for idx, p in enumerate(pp):
        for q in (p[0], p[-1]):
            grid.setdefault((int(q[0] // CELL), int(q[1] // CELL)), set()).add(idx)
    def near(pt, k, pool=None):
        cx, cy = int(pt[0] // CELL), int(pt[1] // CELL)
        found = set(); r = 0
        while r < 60:
            for gx in range(cx - r, cx + r + 1):
                for gy in range(cy - r, cy + r + 1):
                    if max(abs(gx - cx), abs(gy - cy)) != r: continue
                    for idx in grid.get((gx, gy), ()):
                        if pool is None or idx in pool: found.add(idx)
            if len(found) >= k and r >= 1: break
            r += 1
        return found
    seq = []; pos = start; left = set(range(len(pp)))
    while left:
        cand = near(pos, 1, left) or left
        best = None
        for idx in cand:
            p = pp[idx]
            for rev in (False, True):
                dd = dist(p[-1] if rev else p[0], pos)
                if best is None or dd < best[0]: best = (dd, idx, rev)
        _, idx, rev = best
        left.discard(idx); seq.append([idx, rev])
        pos = pp[idx][0] if rev else pp[idx][-1]
    n = len(seq)
    def S(k):
        i, r = seq[k]; return pp[i][-1] if r else pp[i][0]
    def E(k):
        if k < 0: return start
        i, r = seq[k]; return pp[i][0] if r else pp[i][-1]
    where = {seq[k][0]: k for k in range(n)}
    cands = {idx: near(p[0], 12) | near(p[-1], 12) for idx, p in enumerate(pp)}
    improved = True; passes = 0
    while improved and passes < 50:
        improved = False; passes += 1
        for k in range(-1, n - 1):
            pool = cands[seq[k][0]] if k >= 0 else near(start, 12)
            for c in pool:
                j = where[c]
                if j > k: a, b = k + 1, j
                elif j < k: a, b = j + 1, k
                else: continue
                if a > b: continue
                old = dist(E(a - 1), S(a)) + (dist(E(b), S(b + 1)) if b + 1 < n else 0)
                new = dist(E(a - 1), E(b)) + (dist(S(a), S(b + 1)) if b + 1 < n else 0)
                if new < old - 1e-6:
                    seg = seq[a:b + 1][::-1]
                    for it in seg: it[1] = not it[1]
                    seq[a:b + 1] = seg
                    for kk in range(a, b + 1): where[seq[kk][0]] = kk
                    improved = True
    return seq, E(n - 1)

parts = {}        # part -> character -> polylines
for (g, c), p in zip(groups, paths):
    parts.setdefault(g, {}).setdefault(c, []).append(p)
order = []; pos = (0., 0.); left = set(parts)   # order: [(part, polyline)]
while left:
    g = min(left, key=lambda g: min(min(dist(p[0], pos), dist(p[-1], pos))
                                    for pp in parts[g].values() for p in pp))
    left.discard(g)
    for c in sorted(parts[g]):    # a line's characters left to right
        pp = parts[g][c]
        seq, pos = tour(pp, pos)
        order += [(g, pp[i][::-1] if r else pp[i]) for i, r in seq]
print('%d parts' % len(parts))

xs = [q[0] for g, p in order for q in p]; ys = [q[1] for g, p in order for q in p]
assert min(xs) >= 0.5 and max(xs) <= 78.75, (min(xs), max(xs))
assert min(ys) >= 0 and max(ys) <= 60, (min(ys), max(ys))

out = ['; 秋葉原ロボット部 名刺 (AKBROBOT): logo outlines, QR codes filled',
       '; text: Hershey Sans 1-stroke, Japanese from KanjiVG (CC BY-SA 3.0)',
       '; X %.2f..%.2f Y %.2f..%.2f, gaps <=0.2mm joined' % (min(xs), max(xs), min(ys), max(ys)),
       '; order: part by part (logo, each line of text, each QR), nearest part next;',
       ';   a line left to right, 2-opt inside a character',
       '; feed: draw F3000, travel F4000', '',
       'G28', 'G90 ;Absolute programming', 'G21 ;Programming in millimeters (mm)',
       'M5', 'M03 S1 ;Activate laser and set power to 0 (CUSTOM)', 'M5', '']
pen = False; cur = None; draw = travel = 0.
def fmt(p): return 'X%.2f Y%.2f' % p
feed = [None]
def g1(q):   # F is modal: give it only after a travel
    if feed[0] == 3000: return 'G1 ' + fmt(q)
    feed[0] = 3000; return 'G1 %s F3000' % fmt(q)
part_now = None
for g, p in order:
    if g != part_now:             # name the part (the pen lifts between)
        if pen: out.append('M5'); pen = False
        out.append('; ' + LABEL[g]); part_now = g
    if cur is not None and pen and math.dist(cur, p[0]) <= 0.2:
        if fmt(p[0]) != fmt(cur):
            out.append(g1(p[0])); draw += math.dist(cur, p[0])
    else:
        if pen: out.append('M5'); pen = False
        out.append('G00 %s F4000' % fmt(p[0])); feed[0] = None
        if cur is not None: travel += math.dist(cur, p[0])
        out.append('M3'); pen = True
    last = p[0]
    for q in p[1:]:
        if fmt(q) == fmt(last): continue
        out.append(g1(q)); draw += math.dist(last, q); last = q
    cur = p[-1]
if pen: out.append('M5')
out.append('M02\t;End  of program')
open(OUT, 'w').write('\n'.join(out) + '\n')
print('%d paths, %d lines, draw %.0f mm, travel %.0f mm, X %.2f..%.2f Y %.2f..%.2f'
      % (len(order), len(out), draw, travel, min(xs), max(xs), min(ys), max(ys)))
