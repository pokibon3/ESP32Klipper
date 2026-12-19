; Fan and heater commands without [fan] / heaters (gcode.py cmd_default):
; compare.py cases/messages.cfg cases/nofan.gcode
M106
M106 S0
M107
M104 S0
M140
M104 S200
M140 S60
