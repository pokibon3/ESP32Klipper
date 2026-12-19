// Batch mode, as klippy.py -i <gcode> -o <out> -d <dict>: run a G-code file
// through the printer and write the MCU commands to a file instead of
// sending them.  tools/klipper_ref/compare.py runs this and upstream
// Klipper on the same files and compares the two.
//
//   batch_host <printer.cfg> <file.gcode> <out.serial> <klipper.dict>
//
// The buffer settings are Klipper's (no ESP32 memory limits), so the moves
// are planned as Klipper plans them.
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include <cstdio>
#include <string>

#include "chelper_api.h"
#include "klippy/printer.hpp"

namespace kl {
uint64_t now_us() { return (uint64_t)(get_monotonic() * 1e6); }
int64_t heap_free_bytes() { return -1; }
int64_t heap_min_free_bytes() { return -1; }
void heap_monitor_start() {}
} // namespace kl

static bool
read_file(const char *path, std::string *out)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        return false;
    }
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
        out->append(buf, n);
    fclose(f);
    return true;
}

int
main(int argc, char **argv)
{
    if (argc != 5) {
        fprintf(stderr, "usage: %s <printer.cfg> <file.gcode> <out.serial>"
                        " <klipper.dict>\n", argv[0]);
        return 2;
    }
    std::string cfg, gcode;
    if (!read_file(argv[1], &cfg) || !read_file(argv[2], &gcode))
        return 1;

    kl::PrinterOptions opt;
    opt.buffer_time_high = kl::BUFFER_TIME_HIGH;
    opt.queuing = kl::MotionQueuingConfig();
    opt.lookahead_max_moves = 0;
    kl::Printer printer(opt);
    std::string err;
    if (!printer.load_config(cfg, &err)) {
        fprintf(stderr, "Config error: %s\n", err.c_str());
        return 1;
    }
    for (const auto &w : printer.warnings())
        fprintf(stderr, "warning: %s\n", w.c_str());
    if (!printer.connect_file(argv[3], argv[4], &err)) {
        fprintf(stderr, "Connect error: %s\n", err.c_str());
        return 1;
    }
    printer.add_response_listener([](const std::string &msg) {
        if (msg.compare(0, 2, "!!") == 0)
            fprintf(stderr, "%s\n", msg.c_str());
    });
    // One line at a time, as the G-code file input does
    size_t pos = 0;
    int lineno = 0, errors = 0;
    while (pos < gcode.size()) {
        size_t end = gcode.find('\n', pos);
        if (end == std::string::npos)
            end = gcode.size();
        std::string line = gcode.substr(pos, end - pos);
        pos = end + 1;
        lineno++;
        if (!printer.run_script(line, &err)) {
            fprintf(stderr, "line %d: %s: %s\n", lineno, line.c_str(),
                    err.c_str());
            errors++;
        }
    }
    printer.finish_batch();
    printer.disconnect();
    fprintf(stderr, "%d lines, %d errors\n", lineno, errors);
    return 0;
}
