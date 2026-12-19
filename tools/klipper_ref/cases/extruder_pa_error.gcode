; Test case for tools/klipper_ref/compare.py: SET_PRESSURE_ADVANCE
; responses and a range error (extruder.cfg)
SET_PRESSURE_ADVANCE
SET_PRESSURE_ADVANCE EXTRUDER=extruder ADVANCE=0.1
ACTIVATE_EXTRUDER EXTRUDER=extruder
SET_PRESSURE_ADVANCE EXTRUDER=extruder1 ADVANCE=0.1
