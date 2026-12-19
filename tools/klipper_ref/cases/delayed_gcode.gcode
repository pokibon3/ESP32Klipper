; [delayed_gcode]: compare.py cases/messages.cfg cases/delayed_gcode.gcode
; (no DURATION above 0: Klipper's batch run would run it at a time that
; depends on how fast the file is read)
UPDATE_DELAYED_GCODE ID=say_hello DURATION=0
; An error ends Klipper's batch run: last
UPDATE_DELAYED_GCODE ID=nope DURATION=1
