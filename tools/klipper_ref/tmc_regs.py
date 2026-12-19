#!/usr/bin/env python3
# Klipper's TMC register values for a printer.cfg: runs tmc2208.py /
# tmc2209.py from third_party/klipper with the MCU parts stubbed out, and
# prints them like build/host/tmc_regs (one driver per line, in register
# write order).  With --check, runs build/host/tmc_regs too and compares.
#
#   python3 tools/klipper_ref/tmc_regs.py [--check] printer.cfg
#
# This file may be distributed under the terms of the GNU GPLv3 license.
import configparser, os, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__))))
# Klipper's modules need cffi: use the venv of klipper_batch.py
ENV_PY = os.path.join(ROOT, "build", "klippy_env", "bin", "python")
try:
    import cffi  # noqa: F401
except ImportError:
    os.execv(ENV_PY, [ENV_PY] + sys.argv)
sys.path.insert(0, os.path.join(ROOT, "third_party", "klipper", "klippy"))
from extras import tmc, tmc_uart, tmc2208, tmc2209  # noqa: E402

class ConfigError(Exception):
    pass

sentinel = object()

class Config:
    def __init__(self, cp, section):
        self.cp, self.section = cp, section
        self.error = ConfigError
    def get_printer(self):
        return None
    def get_name(self):
        return self.section
    def has_section(self, s):
        return self.cp.has_section(s)
    def getsection(self, s):
        return Config(self.cp, s)
    def _get(self, conv, option, default, minval=None, maxval=None,
             above=None, below=None, note_valid=True):
        if not self.cp.has_option(self.section, option):
            if default is sentinel:
                raise ConfigError("Option '%s' in section '%s' must be"
                                  " specified" % (option, self.section))
            return default
        v = conv(self.cp.get(self.section, option))
        for bad, what, lim in ((minval is not None and v < minval,
                                "minimum of", minval),
                               (maxval is not None and v > maxval,
                                "maximum of", maxval),
                               (above is not None and v <= above,
                                "above", above),
                               (below is not None and v >= below,
                                "below", below)):
            if bad:
                raise ConfigError("Option '%s' in section '%s' must have %s"
                                  " %s" % (option, self.section, what, lim))
        return v
    def get(self, option, default=sentinel, note_valid=True):
        return self._get(str, option, default, note_valid=note_valid)
    def getint(self, option, default=sentinel, minval=None, maxval=None,
               note_valid=True):
        return self._get(int, option, default, minval, maxval,
                         note_valid=note_valid)
    def getfloat(self, option, default=sentinel, minval=None, maxval=None,
                 above=None, below=None, note_valid=True):
        return self._get(float, option, default, minval, maxval, above,
                         below, note_valid=note_valid)
    def getboolean(self, option, default=sentinel, note_valid=True):
        def conv(s):
            return configparser.ConfigParser.BOOLEAN_STATES[s.lower()]
        return self._get(conv, option, default, note_valid=note_valid)
    def getchoice(self, option, choices, default=sentinel, note_valid=True):
        v = self.get(option, default)
        conv = {str(k): k for k in choices}
        return choices[conv[v]]
    def getlists(self, option, default=sentinel, seps=(',',), count=None,
                 parser=str, note_valid=True):
        if not self.cp.has_option(self.section, option):
            return default
        raise ConfigError("getlists(%s) not supported here" % option)

class StubUart:
    # tmc_uart.MCU_TMC_uart without the MCU: keeps the fields
    def __init__(self, config, name_to_reg, fields, max_addr, tmc_frequency):
        self.fields, self.tmc_frequency = fields, tmc_frequency
        config.getint('uart_address', 0, minval=0, maxval=max_addr)
    def get_fields(self):
        return self.fields
    def get_tmc_frequency(self):
        return self.tmc_frequency

class StubCommandHelper:
    # tmc.TMCCommandHelper.__init__ without commands and events
    def __init__(self, config, mcu_tmc, current_helper):
        tmc.TMCMicrostepHelper(config, mcu_tmc)
        self.get_phase_offset = self.get_status = None
    def setup_register_dump(self, read_registers, read_translate=None):
        pass

tmc_uart.MCU_TMC_uart = StubUart
tmc.TMCCommandHelper = StubCommandHelper
tmc.TMCVirtualPinHelper = lambda config, mcu_tmc: None

def klipper_regs(path):
    cp = configparser.RawConfigParser(strict=False, inline_comment_prefixes=(
        ';', '#'))
    text = open(path).read().split("#*# <")[0]
    cp.read_string(text)
    out = []
    for section in cp.sections():
        kind = section.split()[0]
        mod = {"tmc2208": tmc2208.TMC2208, "tmc2209": tmc2209.TMC2209}.get(
            kind)
        if mod is None:
            continue
        drv = mod(Config(cp, section))
        regs = drv.fields.registers
        out.append("%s %s:%s" % (kind, " ".join(section.split()[1:]), "".join(
            " %s=%08x" % (r, v) for r, v in regs.items())))
    return out

def main():
    args = sys.argv[1:]
    check = "--check" in args
    args = [a for a in args if a != "--check"]
    mine = klipper_regs(args[0])
    if not check:
        print("\n".join(mine))
        return
    ours = subprocess.run([os.path.join(ROOT, "build", "host", "tmc_regs"),
                           args[0]], capture_output=True, text=True,
                          check=True).stdout.splitlines()
    if ours == mine:
        print("match: %d drivers" % len(mine))
        return
    for k, o in zip(mine, ours):
        if k != o:
            print("klipper: " + k)
            print("ours:    " + o)
    if len(mine) != len(ours):
        print("klipper %d drivers, ours %d" % (len(mine), len(ours)))
    sys.exit(1)

if __name__ == "__main__":
    main()
