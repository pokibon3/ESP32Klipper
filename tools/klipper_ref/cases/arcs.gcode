; G2/G3 ([gcode_arcs]): compare.py cases/messages.cfg cases/arcs.gcode
G28
G90
G1 X60 Y40 F6000
; quarter, half, clockwise and counterclockwise
G2 X70 Y30 I10 J0
G3 X90 Y30 I10 J0 F3000
; a full circle (target = current position)
G2 I-5 J-5
; helix: Z moves along
G3 X70 Y30 Z8 I-10 J0
; G18 (XZ plane): Y moves linearly
G18
G2 X80 Z3 Y35 I5 K-2.5
G19
G3 Y45 Z6 J5 K1.5
G17
G2 X50.5 Y40.25 I-9.75 J5.125
; offsets (G92) and a tiny arc (one segment)
G92 X0 Y0
G3 X0.2 Y0.2 I0.1 J0.1
