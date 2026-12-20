// Heaters (heaters.py, verify_heater.py) on the simulated MCU, whose ADC
// reads about 25 C on every sensor: the temperatures reported by M105, the
// heater output switched on by M104/M140, the extrude check
// (min_extrude_temp), TEMPERATURE_WAIT, and the thermal runaway check
// shutting the printer down when the hotend does not heat (verify_heater:
// after check_gain_time, 20 s), with the heaters off.
//
//   heater_test [heaters.cfg] [port]
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include <cmath>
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

static void
replace(std::string *s, const std::string &a, const std::string &b)
{
    size_t pos = s->find(a);
    if (pos != std::string::npos)
        s->replace(pos, a.size(), b);
}

static double
number(kl::Printer &p, const std::string &obj, const std::string &key)
{
    kl::JValue v = p.get_status(obj);
    const kl::JValue *f = v.dict ? v.dict->find(key) : nullptr;
    if (!f)
        return NAN;
    return f->t == kl::JValue::T::Int ? (double)f->i : f->f;
}

int
main(int argc, char **argv)
{
    std::string cfgpath = argc > 1 ? argv[1]
                                   : "tools/klipper_ref/cases/heaters.cfg";
    std::string port = argc > 2 ? argv[2] : "sim:build/sim_mcu/sim_mcu";
    std::ifstream f(cfgpath);
    if (!f) {
        fprintf(stderr, "cannot read %s\n", cfgpath.c_str());
        return 2;
    }
    std::stringstream ss;
    ss << f.rdbuf();
    std::string cfg = ss.str();
    // The simulated MCU has its ADC on gpio26..29 only: the temperature
    // sensor moves from gpio24 to gpio28 (stepper_z's dir to gpio9)
    replace(&cfg, "dir_pin: gpio28", "dir_pin: gpio9");
    replace(&cfg, "sensor_pin: gpio24", "sensor_pin: gpio28");
    kl::Printer p;
    std::string err;
    if (!p.load_config(cfg, &err) || !p.connect(port, 250000, &err)) {
        printf("setup failed: %s\n", err.c_str());
        return 1;
    }
    std::vector<std::string> responses;
    p.gcode().set_responder([&](const std::string &m) {
        responses.push_back(m);
        printf("  > %s (t=%.1f)\n", m.c_str(), p.monotonic());
    });
    auto run = [&](const std::string &script, std::string *e = nullptr) {
        std::string e2;
        bool ok = p.run_script(script, e ? e : &e2);
        if (!ok && !e)
            printf("'%s': %s\n", script.c_str(), e2.c_str());
        return ok;
    };
    auto wait = [&](double seconds) {
        double t0 = p.monotonic();
        while (p.monotonic() - t0 < seconds)
            p.poll();
    };
    auto pin = [&](int n) {
        kl::MsgParams sp;
        std::string e;
        if (!p.mcu().serial().send_with_response(
                "sim_get_pin pin=" + std::to_string(n), "sim_pin", &sp, &e))
            return -1;
        return (int)sp.get("level");
    };

    // Temperatures: a few reports (0.3 s each), smoothed over 1 s
    wait(3.);
    double t_ext = number(p, "extruder", "temperature");
    double t_bed = number(p, "heater_bed", "temperature");
    double t_ch = number(p, "temperature_sensor chamber", "temperature");
    check(std::fabs(t_ext - 25.) < 3., "extruder about 25 C ("
                                           + std::to_string(t_ext) + ")");
    check(std::fabs(t_bed - 25.) < 3., "heater_bed about 25 C ("
                                           + std::to_string(t_bed) + ")");
    check(std::fabs(t_ch - 25.) < 3., "temperature_sensor about 25 C ("
                                          + std::to_string(t_ch) + ")");
    responses.clear();
    run("M105");
    check(!responses.empty() && responses.back().find("T0:2") != std::string::npos
              && responses.back().find(" /0.0") != std::string::npos,
          "M105 reports the temperatures");
    check(pin(23) == 0 && pin(21) == 0, "heaters off");
    kl::JValue hs = p.get_status("heaters");
    const kl::JValue *ah = hs.dict ? hs.dict->find("available_heaters") : nullptr;
    check(ah && ah->list && ah->list->size() == 3, "heaters: 3 available");

    // Too cold to extrude (min_extrude_temp 170 by default)
    std::string e;
    check(!run("G1 E1 F300", &e)
              && e.find("Extrude below minimum temp") == 0,
          "cold extrude refused: " + e);
    check(number(p, "extruder", "can_extrude") == 0. ||
              !p.get_status("extruder").dict->find("can_extrude")->b,
          "can_extrude false");

    // Heat: PID at full power on the hotend, watermark on the bed
    double t_heat = p.monotonic();
    run("M104 S200");
    run("M140 S60");
    run("SET_HEATER_TEMPERATURE HEATER=chamber_heater TARGET=30");
    wait(1.);
    check(pin(23) == 1, "hotend heater on");
    check(pin(21) == 1, "bed heater on");
    check(number(p, "extruder", "target") == 200., "extruder target 200");
    check(number(p, "extruder", "power") == 1., "extruder power 1.0");
    double cp = number(p, "heater_generic chamber_heater", "power");
    check(cp > 0. && cp <= 0.8, "chamber heater power within max_power ("
                                    + std::to_string(cp) + ")");
    // (off again: it would trip verify_heater as well)
    run("SET_HEATER_TEMPERATURE HEATER=chamber_heater TARGET=0");
    check(run("TEMPERATURE_WAIT SENSOR=extruder MAXIMUM=100"),
          "TEMPERATURE_WAIT already in range");

    // verify_heater: not heating -> shutdown after check_gain_time (20 s)
    // plus max_error (120) of accumulated error
    while (p.monotonic() - t_heat < 30. && p.klippy_state() == "ready")
        p.poll();
    double dt = p.monotonic() - t_heat;
    printf("  state %s after %.1f s: %s\n", p.klippy_state().c_str(), dt,
           p.state_message().c_str());
    check(p.klippy_state() == "shutdown", "shutdown");
    check(p.state_message().find("Heater extruder not heating at expected"
                                 " rate") != std::string::npos,
          "thermal runaway message");
    check(dt > 20. && dt < 24., "after check_gain_time ("
                                    + std::to_string(dt) + " s)");
    wait(0.5);
    check(pin(23) == 0 && pin(21) == 0, "heaters off after the shutdown");

    p.disconnect();
    printf(failures ? "heater_test FAIL\n" : "heater_test PASS\n");
    return failures ? 1 : 0;
}
