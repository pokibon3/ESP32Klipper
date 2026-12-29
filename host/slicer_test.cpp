// What slicers and Mainsail use during a print (exclude_object.py,
// gcode_move.py, firmware_retraction.py), on the simulated MCU: the parts
// that Klipper's batch mode cannot compare (it stops at the first error and
// prints no file): a failed move leaves the G-code position at the toolhead,
// an object cancelled while its file prints is skipped, the next file
// starts without it, and the status objects.
//
//   slicer_test [slicer.cfg] [port]
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include <cmath>
#include <cstdio>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>

#include "chelper_api.h"
#include "klippy/files.hpp"
#include "klippy/printer.hpp"
#include "klippy_lite/platform.hpp"
#include "moonraker/json.hpp"

namespace kl {
uint64_t now_us() { return (uint64_t)(get_monotonic() * 1e6); }
int64_t heap_free_bytes() { return -1; }
int64_t heap_min_free_bytes() { return -1; }
void heap_monitor_start() {}
int64_t heap_monitor_stop() { return -1; }
std::string task_report() { return ""; }
} // namespace kl

static int failures = 0;

static void
check(bool ok, const std::string &what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok)
        failures++;
}

int
main(int argc, char **argv)
{
    setvbuf(stdout, nullptr, _IOLBF, 0);
    std::string cfgpath = argc > 1 ? argv[1]
                                   : "tools/klipper_ref/cases/slicer.cfg";
    std::string port = argc > 2 ? argv[2] : "sim:build/sim_mcu/sim_mcu";
    std::ifstream f(cfgpath);
    if (!f) {
        fprintf(stderr, "cannot read %s\n", cfgpath.c_str());
        return 2;
    }
    std::stringstream ss;
    ss << f.rdbuf();
    // No homing here
    std::string cfg = ss.str() + "\n[force_move]\nenable_force_move: True\n"
                                 "[virtual_sdcard]\npath: /sd\n";
    kl::Printer p;
    std::string err;
    if (!p.load_config(cfg, &err) || !p.connect(port, 250000, &err)) {
        printf("setup failed: %s\n", err.c_str());
        return 1;
    }
    for (const auto &w : p.warnings())
        check(false, "warning: " + w);
    // Two 10 mm squares per layer, A then B
    std::string job = "EXCLUDE_OBJECT_DEFINE RESET=1\n"
                      "EXCLUDE_OBJECT_DEFINE NAME=a CENTER=15,15 "
                      "POLYGON=[[10,10],[20,10],[20,20],[10,20]]\n"
                      "EXCLUDE_OBJECT_DEFINE NAME=b CENTER=55,15 "
                      "POLYGON=[[50,10],[60,10],[60,20],[50,20.5]]\n"
                      "M83\nG92 E0\n";
    for (int layer = 1; layer <= 14; layer++) {
        job += "G1 Z" + std::to_string(layer * .2) + " F480\n";
        for (int o = 0; o < 2; o++) {
            std::string x0 = o ? "50" : "10", x1 = o ? "60" : "20";
            job += std::string("EXCLUDE_OBJECT_START NAME=") + "ab"[o] + "\n"
                   + "G1 X" + x0 + " Y10 F6000\nG11\n"
                   + "G1 X" + x1 + " Y10 E.3 F3000\n"
                   + "G1 X" + x1 + " Y20 E.3\nG1 X" + x0 + " Y20 E.3\n"
                   + "G1 X" + x0 + " Y10 E.3\nG10\n"
                   + "EXCLUDE_OBJECT_END NAME=" + "ab"[o] + "\n";
        }
    }
    auto fs = std::make_shared<kl::MemoryFileSystem>();
    fs->add("job.gcode", job.data(), job.size());
    p.set_filesystem(fs);
    p.gcode().set_responder([](const std::string &m) {
        printf("  > %s\n", m.c_str());
    });
    auto run = [&](const std::string &script) {
        std::string e;
        bool ok = p.run_script(script, &e);
        if (!ok)
            printf("  '%s': %s\n", script.c_str(), e.c_str());
        return ok;
    };
    auto field = [&](const char *obj, const char *key) {
        kl::JValue v = p.get_status(obj);
        const kl::JValue *f = v.dict ? v.dict->find(key) : nullptr;
        return f ? kl::json_dump(*f) : std::string("(none)");
    };
    const kl::GCodeMoveState &gm = p.gcode_move();
    auto near = [](double a, double b) { return std::fabs(a - b) < 1e-9; };

    check(field("firmware_retraction", "retract_length") == "0.8",
          "firmware_retraction status");
    check(field("exclude_object", "objects") == "[]"
              && field("exclude_object", "excluded_objects") == "[]"
              && field("exclude_object", "current_object") == "null",
          "exclude_object status at start");

    // A failed move
    run("SET_KINEMATIC_POSITION X=10 Y=10 Z=1");
    check(near(gm.last_position[0], 10.), "position after "
                                          "SET_KINEMATIC_POSITION");
    check(!run("G1 X500 F6000"), "move out of range is refused");
    check(near(gm.last_position[0], 10.),
          "G-code position is back at the toolhead");
    run("G91\nG1 X5 F6000\nG90");
    check(near(p.toolhead().commanded_pos()[0], 15.),
          "the next relative move starts there");
    run("SET_GCODE_OFFSET Z=0.15");
    check(field("gcode_move", "homing_origin") == "[0,0,0.15,0]",
          "homing_origin is the Z offset ("
              + field("gcode_move", "homing_origin") + ")");
    run("SET_GCODE_OFFSET Z=0");

    // Cancel B while the file prints: B at x >= 50 is not visited again
    double e_full = 0.;
    for (int pass = 0; pass < 2; pass++) {
        bool cancel = pass == 0, cancelled = false;
        double e0 = p.toolhead().commanded_pos()[3], max_x = 0.;
        int in_b = 0; // polls with the toolhead at B after the cancel
        p.submit_script("SDCARD_PRINT_FILE FILENAME=job.gcode");
        double t0 = p.monotonic();
        while (p.monotonic() - t0 < 60.) {
            p.poll();
            double x = p.toolhead().commanded_pos()[0];
            std::string st = p.print_stats().state;
            if (cancel && !cancelled && p.sdcard_status().progress > .3) {
                cancelled = true;
                p.submit_script("EXCLUDE_OBJECT NAME=b");
            } else if (cancelled && p.sdcard_status().progress > .45) {
                // (the transform follows the first five extrusions)
                in_b += x >= 50.;
            }
            max_x = std::max(max_x, x);
            if (st == "complete" || st == "error")
                break;
        }
        p.wait_moves();
        double e = p.toolhead().commanded_pos()[3] - e0;
        for (double t1 = p.monotonic(); p.monotonic() - t1 < 1.;)
            p.poll(); // (the live position follows)
        kl::JValue tp = p.get_status("toolhead");
        kl::JValue mr = p.get_status("motion_report");
        double e_pos = tp.dict->find("position")->list->at(3).f;
        double e_live = mr.dict->find("live_position")->list->at(3).f;
        check(near(e_pos, e + e0) && std::fabs(e_live - e - e0) < 1e-3
                  && e > 0.,
              "E of toolhead position and live_position ("
                  + std::to_string(e_pos) + ", " + std::to_string(e_live)
                  + ")");
        check(p.print_stats().state == "complete", "file printed");
        if (cancel) {
            check(in_b == 0, "B is not visited after EXCLUDE_OBJECT");
            check(field("exclude_object", "excluded_objects") == "[\"B\"]",
                  "excluded_objects");
            check(field("exclude_object", "objects")
                      == "[{\"name\":\"A\",\"center\":[15,15],\"polygon\":"
                         "[[10,10],[20,10],[20,20],[10,20]]},"
                         "{\"name\":\"B\",\"center\":[55,15],\"polygon\":"
                         "[[50,10],[60,10],[60,20],[50,20.5]]}]",
                  "objects");
            kl::JValue a = p.get_status("exclude_object");
            kl::JValue b = p.get_status("exclude_object");
            check(a.dict->find("objects")->list
                      == b.dict->find("objects")->list,
                  "the same list while it does not change");
            e_full = e;
        } else {
            check(field("exclude_object", "excluded_objects") == "[]",
                  "the next file starts with nothing excluded");
            check(max_x >= 60., "B is printed again");
            check(near(gm.last_position[3], p.toolhead().commanded_pos()[3]),
                  "no extruder offset left");
            printf("filament: %.2f with B cancelled, %.2f whole\n", e_full,
                   e);
            check(e_full < e * .75 && e_full > e * .5,
                  "filament used with B cancelled");
        }
    }
    check(!run("EXCLUDE_OBJECT_DEFINE NAME=c POLYGON=[[1,2"),
          "a bad outline is an error, not a shutdown");
    check(p.is_ready(), "printer still ready");
    p.disconnect();
    printf("%s\n", failures ? "slicer_test FAIL" : "slicer_test PASS");
    return failures ? 1 : 0;
}
