; Moves on every axis, for each kinematics: compare.py cases/<kin>.cfg
; cases/kinematics.gcode (corexz.cfg, hybrid_corexy.cfg, messages.cfg).
; Includes homing after moves (G28 X, G28 Y, G28 Z, G28).
G28
G90
G1 Z10 F600
G1 X50 Y40 F6000
G1 X80 Y100 Z20
G1 X20 Y20 Z5 F3000
G2 X60 Y20 I20 J0
G91
G1 X10 Y-5 Z1
G90
G28 X
G1 X30 Y30 Z15 F6000
G28 Y
G28 Z
G1 X40 Y40 Z2
G28
G1 X10 Y10 Z0
M400
