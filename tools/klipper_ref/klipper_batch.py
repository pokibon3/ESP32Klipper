#!/usr/bin/env python3
"""Run upstream Klipper (third_party/klipper, unmodified) in batch mode on
this Mac and write the commands it would send to the MCU as text, to
compare with ESP32Klipper's output.

    python3 tools/klipper_ref/klipper_batch.py <printer.cfg> <file.gcode> <out.txt>

Batch mode: klippy.py -i <gcode> -o <serial file> -d <MCU data dictionary>;
the dictionary is the virtual MCU's (build/sim_mcu/klipper.dict, from
tools/sim_mcu/build.py).  parsedump.py turns the serial file into one
command per line.

First run sets up build/klippy_env (a Python venv with Klipper's host
packages) and builds klippy/chelper/c_helper.so with the Mac compiler
(Klipper's own build uses GCC-only options, and pyhelper.c/serialqueue.c
include Linux headers: shim/ and components/mcu_link/port stand in).

This file may be distributed under the terms of the GNU GPLv3 license.
"""
import os, re, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = os.path.normpath(os.path.join(HERE, '..', '..'))
KLIPPER = os.path.join(TOP, 'third_party', 'klipper')
CHELPER = os.path.join(KLIPPER, 'klippy', 'chelper')
ENV = os.path.join(TOP, 'build', 'klippy_env')
PY = os.path.join(ENV, 'bin', 'python')
DICT = os.path.join(TOP, 'build', 'sim_mcu', 'klipper.dict')
PACKAGES = ['cffi', 'greenlet', 'jinja2', 'markupsafe', 'pyserial', 'msgspec']


def setup_env():
    if not os.path.exists(PY):
        subprocess.check_call([sys.executable, '-m', 'venv', ENV])
    try:
        subprocess.check_call([PY, '-c', 'import cffi, greenlet, jinja2'],
                              stderr=subprocess.DEVNULL)
    except subprocess.CalledProcessError:
        subprocess.check_call([PY, '-m', 'pip', 'install', '-q'] + PACKAGES)


def build_chelper():
    text = open(os.path.join(CHELPER, '__init__.py')).read()
    block = re.search(r'SOURCE_FILES = \[(.*?)\]', text, re.S).group(1)
    files = [os.path.join(CHELPER, f)
             for f in re.findall(r"'([^']+\.c)'", block)]
    dest = os.path.join(CHELPER, 'c_helper.so')
    if os.path.exists(dest) and all(os.path.getmtime(dest)
                                    >= os.path.getmtime(f)
                                    for f in files + [__file__]):
        return
    # -ffp-contract=off: no fused multiply-add, as Klipper on x86 Linux and
    # as ESP32Klipper (components/chelper); clang on Apple Silicon fuses by
    # default, which moves a step by a clock tick here and there
    subprocess.check_call(
        ['cc', '-Wall', '-O2', '-ffp-contract=off', '-shared', '-fPIC', '-w',
         '-I', os.path.join(HERE, 'shim'),
         '-I', os.path.join(TOP, 'components', 'mcu_link', 'port'),
         '-o', dest] + files)


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    cfg, gcode, out = sys.argv[1:]
    if not os.path.exists(DICT):
        sys.exit('%s not found: run tools/sim_mcu/build.py' % DICT)
    setup_env()
    build_chelper()
    serial = out + '.serial'
    log = out + '.log'
    env = dict(os.environ, KLIPPY_RESPONSES=out + '.responses')
    # A G-code error ends klippy's batch run with status 255 (gcode.py
    # _respond_error -> request_exit('error_exit')): a test case may end
    # with one
    rc = subprocess.call(
        [PY, os.path.join(HERE, 'run_klippy.py'),
         os.path.join(KLIPPER, 'klippy', 'klippy.py'), cfg,
         '-i', gcode, '-o', serial, '-d', DICT, '-l', log], env=env)
    if rc not in (0, 255):
        sys.exit('klippy failed (%d), see %s' % (rc, log))
    with open(out, 'w') as f:
        subprocess.check_call(
            [PY, os.path.join(KLIPPER, 'klippy', 'parsedump.py'), DICT,
             serial], stdout=f)
    print('%s: %d lines (log %s)' % (out, sum(1 for _ in open(out)), log))


if __name__ == '__main__':
    main()
