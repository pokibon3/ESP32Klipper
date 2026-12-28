// Internal RAM and stack measurement with the simulated MCU
// (PLOTTER_MEM_REPORT, sdkconfig.mem).
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#pragma once

#include "sdkconfig.h"

namespace kl {
class Printer;
}

namespace mem_report {
#if CONFIG_PLOTTER_MEM_REPORT
// Note the free internal RAM at a point of the start-up
void stage(const char *name);
// While the file prints: after PLOTTER_MEM_REPORT_SECONDS (0: the whole
// file) ends the link and prints the report for tools/sim_bridge.py
void start(kl::Printer &p);
#else
inline void stage(const char *) {}
inline void start(kl::Printer &) {}
#endif
} // namespace mem_report
