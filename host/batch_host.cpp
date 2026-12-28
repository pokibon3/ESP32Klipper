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
    if (argc != 5 && argc != 6) {
        fprintf(stderr, "usage: %s <printer.cfg> <file.gcode> <out.serial>"
                        " <klipper.dict> [out.responses]\n", argv[0]);
        return 2;
    }
    // The G-code responses, as tools/klipper_ref/run_klippy.py writes
    // Klipper's (KLIPPY_RESPONSES)
    FILE *responses = argc == 6 ? fopen(argv[5], "w") : nullptr;
    std::string cfg, gcode;
    if (!read_file(argv[1], &cfg) || !read_file(argv[2], &gcode))
        return 1;

    kl::PrinterOptions opt;
    opt.buffer_time_high = kl::BUFFER_TIME_HIGH;
    opt.queuing = kl::MotionQueuingConfig();
    opt.lookahead_max_moves = 0;
    kl::Printer printer(opt);
    std::string err;
    std::string cfgpath = argv[1];
    size_t slash = cfgpath.rfind('/');
    printer.set_config_store(std::make_shared<kl::PosixFileSystem>(
        slash == std::string::npos ? "." : cfgpath.substr(0, slash)));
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
    printer.add_response_listener([responses](const std::string &msg) {
        if (msg.compare(0, 2, "!!") == 0)
            fprintf(stderr, "%s\n", msg.c_str());
        if (responses)
            fprintf(responses, "%s\n", msg.c_str());
    });
    // gcode.py GCodeIO._process_data(): read 4096 bytes, run every
    // complete line, then the reactor runs its timers once
    // (Printer::batch_pass()).  A last line without a newline is never run.
    const size_t CHUNK = 4096;
    std::string partial;
    int lineno = 0, errors = 0;
    const bool flush_trace = getenv("FLUSH_TRACE");
    for (size_t off = 0; off < gcode.size(); off += CHUNK) {
        std::string data = partial + gcode.substr(off, CHUNK);
        size_t pos = 0, end;
        while ((end = data.find('\n', pos)) != std::string::npos) {
            std::string line = data.substr(pos, end - pos);
            pos = end + 1;
            lineno++;
            bool ok = printer.run_script(line, &err);
            // FLUSH_TRACE (see motion.cpp): toolhead print time after each
            // line, to find the G-code of a step generation
            if (flush_trace)
                fprintf(stderr, "line %d %.4f\n", lineno,
                        printer.toolhead().print_time());
            if (!ok) {
                fprintf(stderr, "line %d: %s: %s\n", lineno, line.c_str(),
                        err.c_str());
                printer.gcode().respond_error(err); // gcode.py _respond_error
                errors++;
            }
        }
        partial = data.substr(pos);
        printer.batch_pass();
    }
    printer.finish_batch();
    printer.disconnect();
    fprintf(stderr, "%d lines, %d errors\n", lineno, errors);
    if (responses)
        fclose(responses);
    return 0;
}
