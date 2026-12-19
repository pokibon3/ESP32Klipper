#!/usr/bin/env python3
"""Run klippy.py (unmodified) in batch mode, with one fix for batch output:
wait until the serial queue has written everything before closing it.

    run_klippy.py <klipper>/klippy/klippy.py <klippy.py arguments>

klippy exits right after the last commands are queued, and the serial
queue's thread stops without writing what is still queued
(serialqueue_exit()), so the end of the output (e.g. the motor off at the
end) is lost at random.

With KLIPPY_RESPONSES=<file>, the G-code responses ("// ...", "!! ...")
go to that file (in batch mode klippy registers no output for them).

This file may be distributed under the terms of the GNU GPLv3 license.
"""
import os, runpy, sys, time

klippy = os.path.abspath(sys.argv[1])
sys.path.insert(0, os.path.dirname(klippy))
sys.argv = [klippy] + sys.argv[2:]

import serialhdl

_disconnect = serialhdl.SerialReader.disconnect


def disconnect(self):
    end = time.time() + 2.
    while self.serialqueue is not None and time.time() < end:
        if ' ready_bytes=0 upcoming_bytes=0' in self.stats(0.):
            break
        time.sleep(.001)
    _disconnect(self)


serialhdl.SerialReader.disconnect = disconnect

if os.environ.get('KLIPPY_RESPONSES'):
    import gcode
    responses = open(os.environ['KLIPPY_RESPONSES'], 'w')

    _respond = gcode.GCodeDispatch.respond_raw

    def respond_raw(self, msg):
        responses.write(msg + '\n')
        responses.flush()
        _respond(self, msg)

    gcode.GCodeDispatch.respond_raw = respond_raw
runpy.run_path(klippy, run_name='__main__')
