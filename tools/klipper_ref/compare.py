#!/usr/bin/env python3
"""Compare the MCU commands of ESP32Klipper with upstream Klipper's for the
same printer.cfg and G-code file (both in batch mode, no MCU needed).

    python3 tools/klipper_ref/compare.py [--ignore-pins P1,P2] \
        <printer.cfg> <file.gcode> [out_dir]

Runs upstream Klipper (klipper_batch.py) and build/host/batch_host
(ninja -C build/host batch_host), decodes both with Klipper's
parsedump.py, and compares:
  - the configuration commands (as a set: the two number the objects
    (oids) in a different order, so oids are replaced by names made from
    the pins)
  - after that, the commands for each object in order (the order between
    objects depends on when each side flushes, which is not part of the
    result)
  - the G-code responses ("// ...", "!! ...") in order, without Klipper's
    "ok" acks and its state reports at start and exit
--ignore-pins leaves out the objects on those MCU pins (their config and
commands), for a part of the config that ESP32Klipper does not port yet.
Exit status 0 when they match.

This file may be distributed under the terms of the GNU GPLv3 license.
"""
import collections, os, re, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = os.path.normpath(os.path.join(HERE, '..', '..'))
KLIPPER = os.path.join(TOP, 'third_party', 'klipper')
PY = os.path.join(TOP, 'build', 'klippy_env', 'bin', 'python')
DICT = os.path.join(TOP, 'build', 'sim_mcu', 'klipper.dict')
BATCH_HOST = os.path.join(TOP, 'build', 'host', 'batch_host')
MAX_SHOWN = 10
IGNORE_PINS = set()


def ignored(name):
    return name.split(':', 1)[-1] in IGNORE_PINS


def oid_names(config, runtime):
    """Name each oid by what it is (oids are numbered in a different
    order on each side): the pin of its config command; a trsync by the
    endstop that uses it."""
    names = {}
    for line in config:
        cmd = line.split()[0]
        args = dict(a.split('=', 1) for a in line.split()[1:] if '=' in a)
        if ('oid' not in args or not cmd.startswith('config_')
                or cmd == 'config_trsync'):
            continue
        pin = (args.get('pin') or args.get('step_pin') or args.get('rx_pin')
               or '')
        names.setdefault(args['oid'], '%s:%s' % (cmd[7:], pin))
    for line in runtime:
        m = re.match(r'endstop_home oid=(\d+) .*trsync_oid=(\d+)', line)
        if m and m.group(2) != '0' and m.group(1) in names:
            names.setdefault(m.group(2), 'trsync:' + names[m.group(1)])
    return names


def rename(line, names):
    def sub(m):
        name = names.get(m.group(2))
        # trsync_oid=0 in "endstop_home ... clock=0" (stop) is no object
        if name is None or (m.group(1) == 'trsync_oid'
                            and not name.startswith('trsync:')):
            return m.group(0)
        return '%s=%s' % (m.group(1), name)
    return re.sub(r'\b((?:trsync_)?oid)=(\d+)', sub, line)


def split(path):
    """Configuration lines (sorted), and the later commands grouped by
    the object they are for, with oids replaced by names."""
    lines = [l.strip() for l in open(path) if l.strip()]
    n = next(i for i, l in enumerate(lines)
             if l.startswith('finalize_config')) + 1
    config, runtime = lines[:n], lines[n:]
    names = oid_names(config, runtime)
    by_oid = collections.OrderedDict()
    for line in runtime:
        m = re.search(r'\boid=(\d+)', line)
        key = names.get(m.group(1), m.group(1)) if m else '-'
        if ignored(key):
            continue
        by_oid.setdefault(key, []).append(rename(line, names))
    # finalize_config crc depends on the order: compare without it
    for i, l in enumerate(config):
        m = re.match(r'config_trsync oid=(\d+)', l)
        if m and m.group(1) not in names:
            names[m.group(1)] = 'trsync:?'
    def keep(l):
        m = re.search(r'\boid=(\d+)', l)
        return not (m and ignored(names.get(m.group(1), '')))
    config = sorted(rename(l, names) for l in config
                    if not l.startswith(('allocate_oids', 'finalize_config'))
                    and keep(l))
    return config, by_oid


def first_diff(a, b):
    for i, (x, y) in enumerate(zip(a, b)):
        if x != y:
            return i
    return None if len(a) == len(b) else min(len(a), len(b))


def show(name, a, b, i):
    print('  %s: first difference at command %d (Klipper %d, ESP32Klipper %d)'
          % (name, i + 1, len(a), len(b)))
    for j in range(max(0, i - 2), min(max(len(a), len(b)), i + 3)):
        x = a[j] if j < len(a) else '-'
        y = b[j] if j < len(b) else '-'
        mark = '  ' if x == y else '! '
        print('    %s%-60s | %s' % (mark, x, y))


def main():
    args = sys.argv[1:]
    if args[:1] == ['--ignore-pins'] and len(args) > 1:
        IGNORE_PINS.update(p for p in args[1].split(',') if p)
        args = args[2:]
    if len(args) not in (2, 3):
        sys.exit(__doc__)
    cfg, gcode = args[:2]
    out = args[2] if len(args) == 3 else os.path.join(TOP, 'build', 'cmp')
    os.makedirs(out, exist_ok=True)
    base = os.path.splitext(os.path.basename(gcode))[0]
    ref = os.path.join(out, base + '.klipper.txt')
    ours = os.path.join(out, base + '.esp32klipper.txt')
    subprocess.check_call([sys.executable,
                           os.path.join(HERE, 'klipper_batch.py'),
                           cfg, gcode, ref])
    if not os.path.exists(BATCH_HOST):
        sys.exit('%s not found: ninja -C build/host batch_host' % BATCH_HOST)
    serial = ours + '.serial'
    subprocess.check_call([BATCH_HOST, cfg, gcode, serial, DICT,
                           ours + '.responses'])
    with open(ours, 'w') as f:
        subprocess.check_call(
            [PY, os.path.join(KLIPPER, 'klippy', 'parsedump.py'), DICT,
             serial], stdout=f)

    rcfg, roid = split(ref)
    ocfg, ooid = split(ours)
    ok = True
    i = first_diff(rcfg, ocfg)
    if i is not None:
        ok = False
        print('configuration differs')
        show('config', rcfg, ocfg, i)
    shown = 0
    for key in sorted(set(roid) | set(ooid)):
        a, b = roid.get(key, []), ooid.get(key, [])
        i = first_diff(a, b)
        if i is None:
            continue
        ok = False
        if shown < MAX_SHOWN:
            show('oid %s' % key, a, b, i)
        shown += 1
    # Klipper's acks ("ok" after each line) and its state reports at
    # start and exit belong to its G-code terminal (pty), which this port
    # does not have
    rresp = [l for l in open(ref + '.responses').read().splitlines()
             if l != 'ok']
    if rresp[:1] == ['// Klipper state: Ready']:
        rresp = rresp[1:]
    if rresp[-1:] == ['// Klipper state: Disconnect']:
        rresp = rresp[:-1]
    oresp = open(ours + '.responses').read().splitlines()
    i = first_diff(rresp, oresp)
    if i is not None:
        ok = False
        show('responses', rresp, oresp, i)
        shown += 1
    total = sum(len(v) for v in roid.values())
    if ok:
        print('match: %d config lines, %d commands in %d oids, %d responses'
              % (len(rcfg), total, len(roid), len(rresp)))
        return 0
    print('DIFFER (%d oids)' % shown)
    return 1


if __name__ == '__main__':
    sys.exit(main())
