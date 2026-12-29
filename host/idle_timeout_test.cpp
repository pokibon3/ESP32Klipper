// Idle timeout (idle_timeout.py) on the simulated MCU: the states
// Idle -> Printing -> Ready -> Idle, the default gcode (M84: motors off)
// after `timeout` seconds without moves, SET_IDLE_TIMEOUT, and no timeout
// while a command runs.
//
//   idle_timeout_test [printer.cfg] [port]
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

static std::string
state(kl::Printer &p)
{
    kl::JValue v = p.get_status("idle_timeout");
    const kl::JValue *s = v.dict ? v.dict->find("state") : nullptr;
    return s ? s->s : "?";
}

static bool
any_enabled(kl::Printer &p)
{
    for (auto &s : p.steppers())
        if (s->enabled)
            return true;
    return false;
}

// Run the klippy loop for up to `seconds`, until state(p) == want
static double
wait_state(kl::Printer &p, const std::string &want, double seconds)
{
    double t0 = p.monotonic();
    while (p.monotonic() - t0 < seconds) {
        if (state(p) == want)
            return p.monotonic() - t0;
        p.poll();
    }
    return -1.;
}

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
    std::string cfg = "[idle_timeout]\ntimeout: 2\n\n"
                      "[force_move]\nenable_force_move: True\n\n" + ss.str();
    kl::Printer p;
    std::string err;
    if (!p.load_config(cfg, &err) || !p.connect(port, 250000, &err)) {
        printf("setup failed: %s\n", err.c_str());
        return 1;
    }
    std::vector<std::string> responses;
    p.gcode().set_responder([&](const std::string &m) {
        responses.push_back(m);
        printf("  > %s (%s, t=%.3f)\n", m.c_str(), state(p).c_str(),
               p.monotonic());
    });
    auto run = [&](const std::string &script) {
        std::string e;
        bool ok = p.run_script(script, &e);
        if (!ok)
            printf("'%s': %s\n", script.c_str(), e.c_str());
        return ok;
    };

    check(state(p) == "Idle", "starts Idle (got " + state(p) + ")");
    run("SET_KINEMATIC_POSITION X=10 Y=10 Z=5");
    run("G1 X30 Y20 F3000");
    double t = wait_state(p, "Printing", 1.);
    check(t >= 0., "a move: Printing");
    // The move takes ~0.5 s, then READY_TIMEOUT
    t = wait_state(p, "Ready", 3.);
    check(t >= 0., "after the move: Ready (" + std::to_string(t) + " s)");
    check(any_enabled(p), "motors still enabled when Ready");
    // timeout: 2 -> the idle gcode (M84)
    t = wait_state(p, "Idle", 4.);
    check(t > 1.0 && t < 3.0,
          "Idle after the timeout (" + std::to_string(t) + " s)");
    check(!any_enabled(p), "motors off (M84)");

    // SET_IDLE_TIMEOUT
    responses.clear();
    run("SET_IDLE_TIMEOUT TIMEOUT=1.5");
    check(!responses.empty()
              && responses.back().find("Timeout set to 1.50 s")
                     != std::string::npos,
          "SET_IDLE_TIMEOUT reply");
    run("SET_KINEMATIC_POSITION X=10 Y=10 Z=5");
    run("G1 X20 Y10 F3000");
    wait_state(p, "Ready", 3.);
    t = wait_state(p, "Idle", 4.);
    check(t > 0.5 && t < 2.5,
          "new timeout used (" + std::to_string(t) + " s)");

    // No timeout while a command runs (G4 longer than the timeout)
    run("SET_KINEMATIC_POSITION X=10 Y=10 Z=5");
    run("G1 X30 Y20 F3000");
    wait_state(p, "Ready", 3.);
    run("G4 P2500");
    check(state(p) != "Idle", "not Idle during a long command");
    check(any_enabled(p), "motors kept during a long command");
    t = wait_state(p, "Idle", 4.);
    check(t >= 0., "Idle after the command");

    kl::JValue v = p.get_status("idle_timeout");
    const kl::JValue *to = v.dict->find("idle_timeout");
    check(to && to->f == 1.5, "status idle_timeout");
    p.disconnect();
    printf(failures ? "idle_timeout_test FAIL\n" : "idle_timeout_test PASS\n");
    return failures ? 1 : 0;
}
