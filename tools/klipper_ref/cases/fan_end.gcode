; The fan still on at the end: Klipper turns it off on
; "gcode:request_restart" (compare.py cases/fan.cfg cases/fan_end.gcode)
G28
G90
G1 X60 Y40 F6000
M106 S180
G1 X80 Y40
G4 P1000
G1 X70 Y50
