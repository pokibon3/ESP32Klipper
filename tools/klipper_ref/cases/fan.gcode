; [fan], M106/M107: compare.py cases/fan.cfg cases/fan.gcode (software
; PWM) and cases/fan_hw.cfg cases/fan.gcode (hardware PWM, enable pin)
G28
G90
G1 X60 Y40 F6000
M106
G1 X80 Y40
M106 S128
G1 X80 Y60
M400
SHOW_FAN
; below off_below (fan_hw.cfg): off
M106 S20
G1 X60 Y60
; a small step up (no kick start), then a big one (kick start)
M106 S100
M106 S120
G1 X60 Y40
M106 S255
G1 X70 Y50
; overridden by the next request at the same time
M106 S200
M106 S50
G1 X60 Y40
M107
G1 X80 Y40
M106 S255
G4 P50
M106 S0
G1 X60 Y40
M106 S180
G1 X70 Y50
G1 X60 Y40
G4 P1000
G1 X70 Y50
