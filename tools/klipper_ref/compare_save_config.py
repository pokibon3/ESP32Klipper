#!/usr/bin/env python3
# SAVE_CONFIG of Klipper (save_config.py, configfile.py) and of
# ESP32Klipper (build/host/save_config_test) on the same printer.cfg and
# settings: the printed state and the file written must match.
#
#   python3 tools/klipper_ref/compare_save_config.py
#
# This file may be distributed under the terms of the GNU GPLv3 license.
import os, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, '..', '..')
BASE = os.path.join(HERE, 'cases', 'messages.cfg')
OURS = os.path.join(ROOT, 'build', 'host', 'save_config_test')
REF = os.path.join(HERE, 'save_config.py')


def run(cmd):
    p = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
    lines = [l for l in p.stdout.splitlines()
             if not l.startswith('request_restart')]
    return p.returncode, lines


def compare(name, cfg, ops):
    with tempfile.TemporaryDirectory() as tmp:
        ref_out = os.path.join(tmp, 'ref.cfg')
        our_out = os.path.join(tmp, 'ours.cfg')
        for f in (ref_out, our_out):
            open(f, 'w').close()
        rc1, l1 = run([sys.executable, REF, cfg, ref_out] + ops)
        rc2, l2 = run([OURS, cfg, our_out] + ops)
        d1, d2 = open(ref_out).read(), open(our_out).read()
        ok = rc1 == rc2 and l1 == l2 and d1 == d2
        print('%-28s %s' % (name, 'match' if ok else 'DIFFER'))
        if not ok:
            print('  Klipper:      rc %d %s' % (rc1, l1))
            print('  ESP32Klipper: rc %d %s' % (rc2, l2))
            if d1 != d2:
                import difflib
                for l in difflib.unified_diff(d1.splitlines(),
                                              d2.splitlines(), lineterm=''):
                    print('  ' + l)
        return ok, d1


def main():
    if not os.path.exists(OURS):
        print('build first: ninja -C build/host save_config_test')
        return 2
    tmp = tempfile.mkdtemp()
    ok_all = True

    def case(name, cfg, ops):
        nonlocal ok_all
        ok, data = compare(name, cfg, ops)
        ok_all = ok_all and ok
        path = os.path.join(tmp, name + '.cfg')
        open(path, 'w').write(data)
        return path

    first = case('new block', BASE,
                 ['stepper_x:rotation_distance=40.5',
                  'bed_mesh default:points=\\n0.1, 0.2\\n0.3, 0.4',
                  'printer:Max_Accel=3000'])
    case('update and remove', first,
         ['stepper_x:rotation_distance=41', '-bed_mesh default',
          'extruder:control=pid', 'extruder:pid_Kp=22.200'])
    # Hand-edited: the option is set again in the regular part
    edited = os.path.join(tmp, 'edited.cfg')
    data = open(first).read().replace('#rotation_distance: 47.5',
                                      'rotation_distance: 47.5', 1)
    open(edited, 'w').write(data)
    case('regular wins over block', edited, ['printer:max_velocity=200'])
    # Edited below the header: the block is ignored, SAVE_CONFIG refuses
    # (from a block of options that are not required, so the file still
    # loads without it)
    mesh = case('block of a new section', BASE,
                ['bed_mesh default:points=\\n0.1, 0.2\\n0.3, 0.4'])
    broken = os.path.join(tmp, 'broken.cfg')
    open(broken, 'w').write(open(mesh).read() + '# a note added by hand\n')
    case('corrupted block', broken, ['printer:max_velocity=200'])
    case('nothing to save', BASE, ['a:b=1', '-a'])
    case('remove only', first, ['-bed_mesh default'])
    # [include]: an option set in an included file cannot be saved, another
    # can
    inc = os.path.join(tmp, 'include.cfg')
    open(inc, 'w').write(open(BASE).read() + '\n[include inc/*.cfg]\n')
    os.mkdir(inc + '.d')
    open(os.path.join(inc + '.d', 'a.cfg'), 'w').write(
        '[stepper_x]\nrotation_distance: 42\n')
    case('include', inc, ['stepper_y:rotation_distance=41'])
    case('include conflict', inc, ['stepper_x:rotation_distance=41'])
    return 0 if ok_all else 1


if __name__ == '__main__':
    sys.exit(main())
