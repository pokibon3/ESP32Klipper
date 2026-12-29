// Delayed G-code (delayed_gcode.py) on the simulated MCU: initial_duration,
// UPDATE_DELAYED_GCODE (schedule, repeat from its own template, cancel),
// errors reported, and a script due during a command runs after it.
//
//   delayed_gcode_test [printer.cfg] [port]
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "chelper_api.h"
#include "klippy/printer.hpp"
#include "klippy_lite/platform.hpp"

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

struct Resp {
    std::string text;
    double t;
    bool in_command;
};

int
main(int argc, char **argv)
{
    std::string cfgpath = argc > 1 ? argv[1]
                                   : "components/link_tests/skr_pico_test.cfg";
    std::string port = argc > 2 ? argv[2] : "sim:build/sim_mcu/sim_mcu";
    std::ifstream f(cfgpath);
    if (!f) {
        fprintf(stderr, "cannot read %s\n", cfgpath.c_str());
        return 2;
    }
    std::stringstream ss;
    ss << f.rdbuf();
    // Before the SAVE_CONFIG block at the end of the file
    std::string cfg = "[respond]\n\n"
                      "[delayed_gcode once]\n"
                      "initial_duration: 0.5\n"
                      "gcode:\n"
                      "  M118 once\n\n"
                      "[delayed_gcode rep]\n"
                      "gcode:\n"
                      "  M118 rep\n"
                      "  UPDATE_DELAYED_GCODE ID=rep DURATION=0.3\n\n"
                      "[delayed_gcode bad]\n"
                      "gcode:\n"
                      "  UPDATE_DELAYED_GCODE ID=nope DURATION=1\n\n"
                      + ss.str();
    kl::Printer p;
    std::string err;
    if (!p.load_config(cfg, &err) || !p.connect(port, 250000, &err)) {
        printf("setup failed: %s\n", err.c_str());
        return 1;
    }
    double t_ready = p.monotonic();
    std::vector<Resp> resp;
    bool in_command = false;
    p.gcode().set_responder([&](const std::string &m) {
        resp.push_back({m, p.monotonic(), in_command});
        printf("  > %s (t=%.3f)\n", m.c_str(), p.monotonic() - t_ready);
    });
    auto run = [&](const std::string &script) {
        std::string e;
        in_command = true;
        bool ok = p.run_script(script, &e);
        in_command = false;
        if (!ok)
            printf("'%s': %s\n", script.c_str(), e.c_str());
        return ok;
    };
    auto poll_for = [&](double seconds) {
        double t0 = p.monotonic();
        while (p.monotonic() - t0 < seconds)
            p.poll();
    };
    auto count = [&](const std::string &s, size_t from = 0) {
        int n = 0;
        for (size_t i = from; i < resp.size(); i++)
            if (resp[i].text.find(s) != std::string::npos)
                n++;
        return n;
    };

    // initial_duration: 0.5
    poll_for(1.2);
    check(count("once") == 1, "initial_duration: ran once");
    for (const auto &r : resp)
        if (r.text.find("once") != std::string::npos)
            check(r.t - t_ready > 0.4 && r.t - t_ready < 0.7,
                  "initial_duration: after ~0.5 s ("
                      + std::to_string(r.t - t_ready) + ")");
    check(count("rep") == 0, "no initial_duration: not run");

    // Repeats: 0.2, then every 0.3 s from its own template
    size_t from = resp.size();
    run("UPDATE_DELAYED_GCODE ID=rep DURATION=0.2");
    poll_for(1.5);
    int n = count("rep", from);
    check(n >= 4 && n <= 6, "repeats (" + std::to_string(n) + " in 1.5 s)");
    run("UPDATE_DELAYED_GCODE ID=rep DURATION=0");
    from = resp.size();
    poll_for(1.0);
    check(count("rep", from) == 0, "DURATION=0 cancels");

    // An error in the script is reported
    from = resp.size();
    run("UPDATE_DELAYED_GCODE ID=bad DURATION=0.1");
    poll_for(0.5);
    bool reported = false;
    for (size_t i = from; i < resp.size(); i++)
        if (resp[i].text.rfind("!! ", 0) == 0
            && resp[i].text.find("not valid for ID") != std::string::npos)
            reported = true;
    check(reported, "error reported");

    // Due during a command: runs after it
    from = resp.size();
    run("UPDATE_DELAYED_GCODE ID=once DURATION=0.1");
    run("G4 P600");
    poll_for(0.3);
    bool after = count("once", from) == 1;
    for (size_t i = from; i < resp.size(); i++)
        if (resp[i].text.find("once") != std::string::npos
            && resp[i].in_command)
            after = false;
    check(after, "due during G4: runs after it");

    // Bad parameters
    std::string e;
    check(!p.run_script("UPDATE_DELAYED_GCODE ID=once DURATION=-1", &e),
          "DURATION below 0 refused (" + e + ")");
    check(!p.run_script("UPDATE_DELAYED_GCODE ID=missing DURATION=1", &e),
          "unknown ID refused (" + e + ")");
    p.disconnect();
    printf(failures ? "delayed_gcode_test FAIL\n"
                    : "delayed_gcode_test PASS\n");
    return failures ? 1 : 0;
}
