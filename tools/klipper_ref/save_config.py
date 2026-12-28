#!/usr/bin/env python3
# SAVE_CONFIG of Klipper (klippy/configfile.py ConfigAutoSave) on a copy of
# a printer.cfg, for comparing with ESP32Klipper's (host/save_config_test).
#
#   save_config.py <printer.cfg> <out.cfg> [section:option=value | -section]...
#
# The file is loaded (load_main_config), the settings are made with
# configfile.set() / remove_section() in order (a value may hold "\n"),
# then SAVE_CONFIG writes the file, copied to <out.cfg>.  Prints the
# loaded autosave settings and save_config_pending_items.
#
# This file may be distributed under the terms of the GNU GPLv3 license.
import json, os, shutil, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', '..', 'third_party', 'klipper',
                                'klippy'))
import configfile  # noqa: E402


class CommandError(Exception):
    pass


class FakeGCode:
    def register_command(self, *args, **kwargs):
        pass

    def request_restart(self, result):
        print("request_restart(%s)" % (result,))


class FakePrinter:
    command_error = CommandError

    def __init__(self, cfgname):
        self.gcode = FakeGCode()
        self.cfgname = cfgname

    def lookup_object(self, name):
        return self.gcode

    def get_start_args(self):
        return {'config_file': self.cfgname}


class FakeGCmd:
    def error(self, msg):
        return CommandError(msg)


def main():
    src, out, ops = sys.argv[1], sys.argv[2], sys.argv[3:]
    tmp = tempfile.mkdtemp()
    try:
        cfgname = os.path.join(tmp, 'printer.cfg')
        shutil.copy(src, cfgname)
        # Files for [include]: the directory <printer.cfg>.d as "inc"
        if os.path.isdir(src + '.d'):
            shutil.copytree(src + '.d', os.path.join(tmp, 'inc'))
        printer = FakePrinter(cfgname)
        autosave = configfile.ConfigAutoSave(printer)
        regular, auto = autosave.load_main_config()
        print("loaded autosave: %s" % json.dumps(
            [(s, auto.items(s)) for s in auto.sections()]))
        for op in ops:
            if op.startswith('-'):
                autosave.remove_section(op[1:])
                continue
            key, value = op.split('=', 1)
            section, option = key.rsplit(':', 1)
            autosave.set(section, option, value.replace('\\n', '\n'))
        print("pending: %s" % json.dumps(
            autosave.get_status(0.)['save_config_pending_items'],
            sort_keys=True))
        try:
            autosave.cmd_SAVE_CONFIG(FakeGCmd())
        except CommandError as e:
            print("!! %s" % (e,))
            return 1
        names = [n for n in os.listdir(tmp) if n not in ('printer.cfg', 'inc')]
        print("files: %s" % (sorted(len(n) for n in names),))
        shutil.copy(cfgname, out)
    finally:
        shutil.rmtree(tmp)
    return 0


if __name__ == '__main__':
    sys.exit(main())
