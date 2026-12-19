; [output_pin] on hardware PWM: compare.py cases/fan_hw.cfg
; cases/hwpin.gcode
G28
G90
G1 X60 Y40 F6000
SET_PIN PIN=HWPIN VALUE=0.75
G1 X70 Y40
SET_PIN PIN=HWPIN VALUE=0
G1 X60 Y40
SET_PIN PIN=HWPIN VALUE=0.5
G1 X70 Y40
