"""Glyph outlines from a TrueType font (.ttf, or one face of a .ttc), with
the Python standard library only: the tables cmap (formats 4 and 12), head,
hhea, hmtx, loca and glyf (simple and composite glyphs).  Fonts with CFF
outlines (.otf) are not read.

    f = TTFont('/System/Library/Fonts/Supplemental/DIN Alternate Bold.ttf')
    for contour in f.contours('P', seg=0.05):   # in em units (1 = em)
        ...
    f.advance('P')                                # em units
    TTFont.faces(path)                            # names of a .ttc's faces
"""
import struct


class TTFont:
    def __init__(self, path, face=0):
        self.data = d = open(path, 'rb').read()
        off = 0
        if d[:4] == b'ttcf':
            n = struct.unpack('>I', d[8:12])[0]
            off = struct.unpack('>%dI' % n, d[12:12 + 4 * n])[face]
        num = struct.unpack('>H', d[off + 4:off + 6])[0]
        self.tables = {}
        for i in range(num):
            tag, _, toff, tlen = struct.unpack('>4sIII', d[off + 12 + 16 * i:off + 28 + 16 * i])
            self.tables[tag.decode('latin-1')] = (toff, tlen)
        if 'glyf' not in self.tables:
            raise ValueError('no TrueType outlines (glyf) in %s' % path)
        h = self.tables['head'][0]
        self.upem = struct.unpack('>H', d[h + 18:h + 20])[0]
        self.loca_long = struct.unpack('>h', d[h + 50:h + 52])[0] == 1
        hh = self.tables['hhea'][0]
        self.num_hmetrics = struct.unpack('>H', d[hh + 34:hh + 36])[0]
        self.cmap = self._cmap()

    @staticmethod
    def faces(path):
        """(index, family subfamily) of each face of a font file."""
        d = open(path, 'rb').read()
        n = struct.unpack('>I', d[8:12])[0] if d[:4] == b'ttcf' else 1
        return [(i, TTFont(path, i).name()) for i in range(n)]

    def name(self):
        d = self.data; o = self.tables['name'][0]
        count, soff = struct.unpack('>HH', d[o + 2:o + 6])
        found = {}
        for i in range(count):
            pid, eid, lid, nid, ln, so = struct.unpack('>6H', d[o + 6 + 12 * i:o + 18 + 12 * i])
            if nid in (1, 2, 4) and pid == 3 and eid == 1 and lid == 0x409:
                found[nid] = d[o + soff + so:o + soff + so + ln].decode('utf-16-be')
        return found.get(4) or '%s %s' % (found.get(1, '?'), found.get(2, ''))

    def _cmap(self):
        d = self.data; o = self.tables['cmap'][0]
        n = struct.unpack('>H', d[o + 2:o + 4])[0]
        best = None
        for i in range(n):
            pid, eid, so = struct.unpack('>HHI', d[o + 4 + 8 * i:o + 12 + 8 * i])
            fmt = struct.unpack('>H', d[o + so:o + so + 2])[0]
            if pid in (0, 3) and fmt in (4, 12) and (best is None or fmt == 12):
                best = (o + so, fmt)
        m = {}
        s, fmt = best
        if fmt == 4:
            segx2 = struct.unpack('>H', d[s + 6:s + 8])[0]; seg = segx2 // 2
            ends = struct.unpack('>%dH' % seg, d[s + 14:s + 14 + segx2])
            starts = struct.unpack('>%dH' % seg, d[s + 16 + segx2:s + 16 + 2 * segx2])
            deltas = struct.unpack('>%dh' % seg, d[s + 16 + 2 * segx2:s + 16 + 3 * segx2])
            ro = s + 16 + 3 * segx2
            offs = struct.unpack('>%dH' % seg, d[ro:ro + segx2])
            for k in range(seg):
                for c in range(starts[k], ends[k] + 1):
                    if c == 0xFFFF: continue
                    if offs[k] == 0:
                        g = (c + deltas[k]) & 0xFFFF
                    else:
                        a = ro + 2 * k + offs[k] + 2 * (c - starts[k])
                        g = struct.unpack('>H', d[a:a + 2])[0]
                        if g: g = (g + deltas[k]) & 0xFFFF
                    m[c] = g
        else:
            ng = struct.unpack('>I', d[s + 12:s + 16])[0]
            for k in range(ng):
                a, b, g = struct.unpack('>III', d[s + 16 + 12 * k:s + 28 + 12 * k])
                for c in range(a, b + 1):
                    m[c] = g + c - a
        return m

    def advance(self, ch):
        g = self.cmap.get(ord(ch), 0)
        o = self.tables['hmtx'][0]
        i = min(g, self.num_hmetrics - 1)
        return struct.unpack('>H', self.data[o + 4 * i:o + 4 * i + 2])[0] / self.upem

    def _glyph_range(self, g):
        d = self.data; lo = self.tables['loca'][0]
        if self.loca_long:
            a, b = struct.unpack('>II', d[lo + 4 * g:lo + 4 * g + 8])
        else:
            a, b = struct.unpack('>HH', d[lo + 2 * g:lo + 2 * g + 4]); a *= 2; b *= 2
        return self.tables['glyf'][0] + a, b - a

    def _points(self, g):
        """Contours of glyph g: lists of (x, y, on_curve) in font units."""
        d = self.data
        o, ln = self._glyph_range(g)
        if ln == 0:
            return []
        nc = struct.unpack('>h', d[o:o + 2])[0]
        if nc >= 0:
            ends = struct.unpack('>%dH' % nc, d[o + 10:o + 10 + 2 * nc])
            p = o + 10 + 2 * nc
            il = struct.unpack('>H', d[p:p + 2])[0]; p += 2 + il
            npts = ends[-1] + 1 if nc else 0
            flags = []
            while len(flags) < npts:
                f = d[p]; p += 1; flags.append(f)
                if f & 8:
                    r = d[p]; p += 1; flags.extend([f] * r)
            xs = []; v = 0
            for f in flags:
                if f & 2:
                    dx = d[p]; p += 1; v += dx if f & 16 else -dx
                elif not f & 16:
                    v += struct.unpack('>h', d[p:p + 2])[0]; p += 2
                xs.append(v)
            ys = []; v = 0
            for f in flags:
                if f & 4:
                    dy = d[p]; p += 1; v += dy if f & 32 else -dy
                elif not f & 32:
                    v += struct.unpack('>h', d[p:p + 2])[0]; p += 2
                ys.append(v)
            out = []; s = 0
            for e in ends:
                out.append([(xs[i], ys[i], flags[i] & 1) for i in range(s, e + 1)]); s = e + 1
            return out
        # Composite glyph
        out = []; p = o + 10
        while True:
            flags, gi = struct.unpack('>HH', d[p:p + 4]); p += 4
            if flags & 1:
                a1, a2 = struct.unpack('>hh', d[p:p + 4]); p += 4
            else:
                a1, a2 = struct.unpack('>bb', d[p:p + 2]); p += 2
            xx, xy, yx, yy = 1., 0., 0., 1.
            if flags & 8:
                xx = yy = struct.unpack('>h', d[p:p + 2])[0] / 16384; p += 2
            elif flags & 0x40:
                xx, yy = [v / 16384 for v in struct.unpack('>hh', d[p:p + 4])]; p += 4
            elif flags & 0x80:
                xx, xy, yx, yy = [v / 16384 for v in struct.unpack('>4h', d[p:p + 8])]; p += 8
            dx, dy = (a1, a2) if flags & 2 else (0, 0)   # point matching: not supported
            for c in self._points(gi):
                out.append([(xx * x + yx * y + dx, xy * x + yy * y + dy, on) for x, y, on in c])
            if not flags & 0x20:
                break
        return out

    def contours(self, ch, seg=0.02):
        """Closed polylines of a character in em units (y up), quadratic
        curves cut into pieces about seg em long."""
        g = self.cmap.get(ord(ch), 0)
        u = float(self.upem)
        res = []
        for c in self._points(g):
            if not c:
                continue
            pts = [(x / u, y / u, on) for x, y, on in c]
            # Start on an on-curve point (or the midpoint of two off-curve ones)
            k = next((i for i, q in enumerate(pts) if q[2]), None)
            if k is None:
                a, b = pts[0], pts[1]
                pts = [((a[0] + b[0]) / 2, (a[1] + b[1]) / 2, 1)] + pts[1:] + pts[:1]
            else:
                pts = pts[k:] + pts[:k]
            pl = [pts[0][:2]]
            i = 1; n = len(pts)
            cur = pts[0]
            while i <= n:
                q = pts[i % n]
                if q[2]:
                    pl.append(q[:2]); cur = q; i += 1
                    continue
                nxt = pts[(i + 1) % n]
                end = nxt if nxt[2] else ((q[0] + nxt[0]) / 2, (q[1] + nxt[1]) / 2, 1)
                L = ((cur[0] - q[0]) ** 2 + (cur[1] - q[1]) ** 2) ** .5 + \
                    ((q[0] - end[0]) ** 2 + (q[1] - end[1]) ** 2) ** .5
                steps = max(2, int(L / seg))
                for s in range(1, steps + 1):
                    t = s / steps
                    pl.append(((1 - t) ** 2 * cur[0] + 2 * (1 - t) * t * q[0] + t * t * end[0],
                               (1 - t) ** 2 * cur[1] + 2 * (1 - t) * t * q[1] + t * t * end[1]))
                cur = end
                i += 2 if nxt[2] else 1
            if pl[-1] != pl[0]:
                pl.append(pl[0])
            res.append(pl)
        return res
