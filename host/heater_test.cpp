// Heaters (heaters.py, verify_heater.py, pid_calibrate.py, heater_fan.py)
// on the simulated MCU, whose ADC reads about 25 C, and the hotend warms
// with its heater (sim_heater): the temperatures reported by M105, the
// heater outputs switched on by M104/M140, the extrude check
// (min_extrude_temp), the heater fan, M109 and the PID holding 200 C,
// PID_CALIBRATE, and the thermal runaway check shutting the printer down
// when the hotend does not heat (verify_heater: after check_gain_time,
// 20 s), with the heaters off.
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
#include "moonraker/moonraker.hpp"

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
    setvbuf(stdout, nullptr, _IOLBF, 0);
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
    // The simulated hotend's thermistor (sim_heater) is a "Generic 3950"
    replace(&cfg, "sensor_type: EPCOS 100K B57560G104F",
            "sensor_type: Generic 3950");
    // PID parameters for the simulated hotend (from its PID_CALIBRATE)
    replace(&cfg, "pid_Kp: 21.527\npid_Ki: 1.063\npid_Kd: 108.982",
            "pid_Kp: 14.6\npid_Ki: 4.9\npid_Kd: 10.9");
    kl::Printer p;
    std::string err;
    if (!p.load_config(cfg, &err) || !p.connect(port, 250000, &err)) {
        printf("setup failed: %s\n", err.c_str());
        return 1;
    }
    // Moonraker's temperature store (data_store.py), ticked by wait()
    auto fs = std::make_shared<kl::PosixFileSystem>("build/host");
    kl::Moonraker mr(p, fs, fs, kl::Moonraker::Options());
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
    double last_tick = 0.;
    auto wait = [&](double seconds) {
        double t0 = p.monotonic();
        while (p.monotonic() - t0 < seconds) {
            p.poll();
            if (p.monotonic() - last_tick > .2) {
                last_tick = p.monotonic();
                mr.tick();
            }
        }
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
    auto mcu_cmd = [&](const std::string &c) {
        std::string e2;
        p.mcu().serial().send(c, &e2);
    };
    // The hotend warms: 20 C/s at full power, losing 8%/s of the
    // difference to 25 C (275 C at most), sensor lag 1 s
    mcu_cmd("sim_heater adc_pin=27 heater_pin=23 rate=20000 loss=80000"
            " tau=1000");
    check(pin(17) == 0, "heater_fan off while cold");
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
    wait(1.);
    check(pin(17) == 1, "heater_fan on with a target");
    // (the bed and the chamber do not warm: off again before verify_heater
    // stops them)
    run("M140 S0");
    run("SET_HEATER_TEMPERATURE HEATER=chamber_heater TARGET=0");
    check(run("TEMPERATURE_WAIT SENSOR=heater_bed MAXIMUM=100"),
          "TEMPERATURE_WAIT already in range");

    // M109: waits until the PID settles at the target
    responses.clear();
    check(run("M109 S200"), "M109 S200");
    double t_reached = p.monotonic() - t_heat;
    t_ext = number(p, "extruder", "temperature");
    check(std::fabs(t_ext - 200.) < 2., "at 200 C after M109 ("
                                            + std::to_string(t_ext) + ", "
                                            + std::to_string(t_reached)
                                            + " s)");
    check(responses.size() >= 5, "M109 reports the temperature each second ("
                                     + std::to_string(responses.size())
                                     + ")");
    double tmin = 1e9, tmax = -1e9;
    for (int i = 0; i < 20; i++) {
        wait(.5);
        double t = number(p, "extruder", "temperature");
        tmin = std::min(tmin, t);
        tmax = std::max(tmax, t);
    }
    check(tmin > 197. && tmax < 203., "holds 200 C for 10 s ("
                                          + std::to_string(tmin) + ".."
                                          + std::to_string(tmax) + ")");
    // server.temperature_store: a sample a second of each sensor
    std::string body;
    mr.http_api("/server/temperature_store", kl::JValue::make_dict(), &body);
    kl::JValue tsv;
    std::string jerr;
    bool parsed = kl::JTemplate::eval_expression(body, &tsv, &jerr);
    const kl::JValue *res = parsed && tsv.dict ? tsv.dict->find("result")
                                               : nullptr;
    auto series = [&](const std::string &sensor, const std::string &f) {
        const kl::JValue *sv = res && res->dict ? res->dict->find(sensor)
                                                : nullptr;
        const kl::JValue *a = sv && sv->dict ? sv->dict->find(f) : nullptr;
        return a && a->list ? a->list.get() : nullptr;
    };
    auto *temps = series("extruder", "temperatures");
    auto *targets = series("extruder", "targets");
    check(temps && temps->size() >= 8 && targets
              && targets->size() == temps->size()
              && series("extruder", "powers"),
          "temperature_store: extruder temperatures, targets, powers ("
              + std::to_string(temps ? temps->size() : 0) + ")");
    auto num = [](const kl::JValue &v) {
        return v.t == kl::JValue::T::Int ? (double)v.i : v.f;
    };
    check(temps && !temps->empty()
              && std::fabs(num(temps->back()) - 200.) < 3.
              && num(targets->back()) == 200.,
          "temperature_store: last sample at 200 C");
    check(series("temperature_sensor chamber", "temperatures")
              && !series("temperature_sensor chamber", "targets")
              && series("heater_generic chamber_heater", "temperatures")
              && series("heater_bed", "temperatures"),
          "temperature_store: every sensor, with its own fields");
    check(number(p, "heater_fan hotend_fan", "speed") == 1.,
          "heater_fan status speed 1");

    double pw = number(p, "extruder", "power");
    check(pw > 0.05 && pw < 0.95, "PID power between ("
                                      + std::to_string(pw) + ")");
    check(run("G1 E1 F300"), "hot extrude allowed");

    // PID_CALIBRATE: oscillates around 180 C, reports the parameters
    responses.clear();
    double t_cal = p.monotonic();
    check(run("PID_CALIBRATE HEATER=extruder TARGET=180"), "PID_CALIBRATE");
    double kp = 0., ki = 0., kd = 0.;
    for (auto &r : responses)
        if (sscanf(r.c_str(), "// PID parameters: pid_Kp=%lf pid_Ki=%lf"
                   " pid_Kd=%lf", &kp, &ki, &kd) == 3
            || sscanf(r.c_str(), "PID parameters: pid_Kp=%lf pid_Ki=%lf"
                      " pid_Kd=%lf", &kp, &ki, &kd) == 3)
            break;
    printf("  PID_CALIBRATE: %.1f s, Kp=%.3f Ki=%.3f Kd=%.3f\n",
           p.monotonic() - t_cal, kp, ki, kd);
    check(kp > 1. && ki > 0. && kd > 0., "PID parameters reported");
    check(std::fabs(kp / 14.6 - 1.) < .3 && std::fabs(ki / 4.9 - 1.) < .3
              && std::fabs(kd / 10.9 - 1.) < .3,
          "PID parameters close to the configured ones (within 30%)");
    check(number(p, "extruder", "target") == 0., "target 0 after PID_CALIBRATE");
    {
        kl::JValue cs = p.get_status("configfile");
        const kl::JValue *pend = cs.dict->find("save_config_pending");
        const kl::JValue *items = cs.dict->find("save_config_pending_items");
        const kl::JValue *ex = items && items->dict
                                   ? items->dict->find("extruder") : nullptr;
        const kl::JValue *pk = ex && ex->dict ? ex->dict->find("pid_Kp")
                                              : nullptr;
        char kps[32];
        snprintf(kps, sizeof(kps), "%.3f", kp);
        check(pend && pend->b && pk && pk->s == kps,
              "PID_CALIBRATE: results pending for SAVE_CONFIG");
    }

    // verify_heater: the heater stops heating (rate 0) -> shutdown after
    // check_gain_time (20 s) plus max_error (120) of accumulated error
    mcu_cmd("sim_heater adc_pin=27 heater_pin=23 rate=0 loss=80000"
            " tau=1000");
    wait(3.);
    t_heat = p.monotonic();
    run("M104 S200");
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
