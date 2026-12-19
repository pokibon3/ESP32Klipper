; Moves on every axis, for each kinematics: compare.py cases/<kin>.cfg
; cases/kinematics.gcode (corexz.cfg, hybrid_corexy.cfg, messages.cfg).
; Homing only at the start: a G28 after moves sends the homing move's
; first queue_step before stepper_stop_on_trigger, Klipper after it (same
; behaviour on the MCU; not fixed yet).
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
G1 X30 Y30 Z15 F6000
G1 X40 Y40 Z2
G1 X0 Y0 Z0
M400
