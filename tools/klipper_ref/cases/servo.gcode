; [servo], SET_SERVO: compare.py cases/servo.cfg cases/servo.gcode
SHOW_SERVOS
G28
G90
G1 X60 Y40 F6000
SET_SERVO SERVO=pen ANGLE=90
G1 X80 Y40
SET_SERVO SERVO=pen ANGLE=30
SET_SERVO SERVO=lift WIDTH=0.0012
G1 X80 Y60
; the same value again (discarded), then out of range (clamped)
SET_SERVO SERVO=pen ANGLE=30
SET_SERVO SERVO=lift ANGLE=400
G1 X60 Y60
; one after the other: each starts at a PWM cycle
SET_SERVO SERVO=pen ANGLE=0
G4 P5
SET_SERVO SERVO=pen ANGLE=180
G4 P5
SET_SERVO SERVO=pen ANGLE=45
G1 X60 Y40
; pulses off
SET_SERVO SERVO=pen WIDTH=0
G1 X70 Y50
G4 P1000
G1 X60 Y40
