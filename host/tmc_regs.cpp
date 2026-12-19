// Prints the TMC register values computed from printer.cfg, before any
// connect (so without "dedge"), one driver per line in register write
// order.  tools/klipper_ref/tmc_regs.py prints Klipper's values in the same
// format (tmc2208.py / tmc2209.py with the MCU parts stubbed out).
//
//   tmc_regs printer.cfg
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#include "klippy/printer.hpp"
#include "klippy/tmc2209.hpp"
#include "klippy_lite/platform.hpp"

namespace kl {
uint64_t now_us() { return (uint64_t)(get_monotonic() * 1e6); }
int64_t heap_free_bytes() { return -1; }
int64_t heap_min_free_bytes() { return -1; }
void heap_monitor_start() {}
int64_t heap_monitor_stop() { return -1; }
std::string task_report() { return ""; }
} // namespace kl

int
main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: tmc_regs printer.cfg\n");
        return 2;
    }
    std::ifstream f(argv[1]);
    std::stringstream ss;
    ss << f.rdbuf();
    kl::Printer p;
    std::string err;
    if (!p.load_config(ss.str(), &err)) {
        printf("config error: %s\n", err.c_str());
        return 1;
    }
    for (auto &t : p.tmcs()) {
        printf("%s %s:", t->kind().c_str(), t->stepper_name().c_str());
        for (const auto &r : t->registers())
            printf(" %s=%08x", r.first.c_str(), (unsigned)r.second);
        printf("\n");
    }
    return 0;
}
