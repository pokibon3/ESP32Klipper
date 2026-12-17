#!/usr/bin/env python3
"""Draw the pen-down lines of a plotter G-code file (M3 / M5) as an SVG.

    python3 tools/card/gcode_preview.py card.gcode card.svg
"""
import re,sys
f,out=sys.argv[1],sys.argv[2]
x=y=0;pen=False;segs=[];travel=0;draw=0
import math
for l in open(f):
    l=l.split(';')[0].strip()
    if not l: continue
    c=re.match(r'[A-Za-z]+[0-9]*',l).group(0).upper()
    if c in('M3','M03'): pen=True
    elif c=='M5': pen=False
    elif c in('G0','G00','G1','G01'):
        m=re.search(r'X(-?[\d.]+)',l); n=re.search(r'Y(-?[\d.]+)',l)
        nx=float(m.group(1)) if m else x; ny=float(n.group(1)) if n else y
        d=math.hypot(nx-x,ny-y)
        if pen and c in('G1','G01'): segs.append((x,y,nx,ny)); draw+=d
        else: travel+=d
        x,y=nx,ny
W,H=80,56
p=''.join('M%.2f %.2fL%.2f %.2f'%(a,H-b,c,H-d) for a,b,c,d in segs)
open(out,'w').write('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 %d %d" width="%dmm" height="%dmm"><rect width="100%%" height="100%%" fill="#fff"/><path d="%s" stroke="#000" stroke-width="0.12" fill="none" stroke-linecap="round"/></svg>'%(W,H,W,H,p))
print('draw %.0f mm, travel %.0f mm, segs %d'%(draw,travel,len(segs)))
