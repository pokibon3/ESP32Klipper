// Fans: extras/fan.py ([fan], M106/M107) and extras/heater_fan.py
// ([heater_fan]).  The fan's PWM
// (software or hardware_pwm) goes through the same request queue as
// [output_pin]: at the print time of the moves before the command, with
// max_power, off_below, kick_start_time (full power first) and an
// optional enable_pin.  No tachometer (rpm is None).
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "klippy/printer.hpp"
#include "printer_internal.hpp"

#include <algorithm>
#include <cmath>

namespace kl {

Printer::Fan *
Printer::setup_fan(ConfigSection sec, double default_shutdown_speed,
                   std::string *err)
{
    // fan.Fan(config, default_shutdown_speed)
    const std::string name = sec.get_name();
    set_section_order(name);
    auto f = std::make_unique<Fan>();
    f->name = name;
    f->max_power = sec.getfloat("max_power", 1., NAN, 1., 0.);
    f->kick_start_time = sec.getfloat("kick_start_time", 0.1, 0.);
    f->off_below = sec.getfloat("off_below", 0., 0., 1.);
    double cycle_time = sec.getfloat("cycle_time", 0.010, NAN, NAN, 0.);
    bool hardware_pwm = sec.getboolean("hardware_pwm", false);
    double shutdown_speed = sec.getfloat("shutdown_speed",
                                         default_shutdown_speed, 0., 1.);
    if (sec.has("tachometer_pin")) {
        *err = "tachometer_pin is not supported yet ([" + name + "])";
        return nullptr;
    }

    // ppins.setup_pin('pwm', pin)
    auto pwm = std::make_unique<OutputPin>();
    pwm->name = name;
    if (!lookup_pin(sec.get("pin"), true, false, nullptr, &pwm->pin, err))
        return nullptr;
    pwm->is_pwm = true;
    pwm->hardware_pwm = hardware_pwm;
    pwm->cycle_time = cycle_time;
    // setup_start_value(0., shutdown_power)
    double start = 0.;
    double shutdown = std::max(0., std::min(f->max_power, shutdown_speed));
    if (pwm->pin.invert) {
        start = 1. - start;
        shutdown = 1. - shutdown;
    }
    pwm->start_value = std::max(0., std::min(1., start));
    pwm->shutdown_value = std::max(0., std::min(1., shutdown));
    if (!hardware_pwm && pwm->shutdown_value != 0.
        && pwm->shutdown_value != 1.) {
        *err = "shutdown value must be 0.0 or 1.0 on soft pwm";
        return nullptr;
    }
    pwm->se = mq_->allocate_syncemitter(name.c_str(), false);
    Fan *fp = f.get();
    f->pwm = pwm.get();
    // GCodeRequestQueue(config, mcu, self._apply_speed); the PWM pin is set
    // up before the enable pin, as in fan.py
    pwm->apply = [this, fp](double pt, double value, double *next_min_time) {
        return (OutputPin::Action)fan_apply_speed(*fp, pt, value,
                                                  next_min_time);
    };
    output_pin_setup_queue(*pwm);

    if (sec.has("enable_pin")) {
        // ppins.setup_pin('digital_out', enable_pin): no queue of its
        // own, set from the fan's request callback
        auto en = std::make_unique<OutputPin>();
        en->name = name + " enable_pin";
        if (!lookup_pin(sec.get("enable_pin"), true, false, nullptr, &en->pin,
                        err))
            return nullptr;
        en->is_pwm = false;
        if (en->pin.invert) {
            en->start_value = 1.;
            en->shutdown_value = 1.;
        }
        en->se = mq_->allocate_syncemitter(en->name.c_str(), false);
        OutputPin *ep = en.get();
        reserved_move_slots_++;
        mcu_.register_config_callback([this, ep] { output_pin_config(*ep); });
        f->enable = ep;
        fan_pins_.push_back(std::move(en));
    }
    if (config_.has_error()) {
        *err = config_.error();
        return nullptr;
    }
    fan_pins_.push_back(std::move(pwm));
    fans_.push_back(std::move(f));
    return fp;
}

bool
Printer::load_fan(std::set<std::string> *handled, std::string *err)
{
    // PrinterFan ([fan])
    if (!config_.has_section("fan"))
        return true;
    fan_ = setup_fan(config_.getsection("fan"), 0., err);
    if (!fan_)
        return false;
    gcode_.register_command("M106", [this](GCodeCommand &g, std::string *e) {
        // Set fan speed
        double def = 255., s;
        if (!g.get_float("S", &s, e, &def, 0.))
            return false;
        output_pin_queue_gcode_request(*fan_->pwm, s / 255.);
        return true;
    });
    gcode_.register_command("M107", [this](GCodeCommand &, std::string *) {
        // Turn fan off
        output_pin_queue_gcode_request(*fan_->pwm, 0.);
        return true;
    });
    handled->insert("fan");
    return true;
}

bool
Printer::load_heater_fan(const std::string &name, std::string *err)
{
    // heater_fan.py PrinterHeaterFan: on while a heater has a target or is
    // above heater_temp (checked every second once ready)
    ConfigSection sec = config_.getsection(name);
    Fan *f = setup_fan(sec, 1., err);
    if (!f)
        return false;
    std::string heaters = sec.get("heater", "extruder");
    size_t pos = 0;
    while (pos <= heaters.size()) {
        size_t comma = heaters.find(',', pos);
        std::string h = heaters.substr(pos, comma == std::string::npos
                                                ? std::string::npos
                                                : comma - pos);
        pos = comma == std::string::npos ? heaters.size() + 1 : comma + 1;
        size_t b = h.find_first_not_of(" \t\r\n");
        size_t e = h.find_last_not_of(" \t\r\n");
        if (b != std::string::npos)
            f->heater_names.push_back(h.substr(b, e - b + 1));
    }
    f->heater_temp = sec.getfloat("heater_temp", 50.);
    f->fan_speed = sec.getfloat("fan_speed", 1., 0., 1.);
    f->heater_fan = true;
    if (config_.has_error()) {
        *err = config_.error();
        return false;
    }
    return true;
}

bool
Printer::heater_fans_lookup(std::string *err)
{
    // PrinterHeaterFan.handle_ready(): lookup_heater() of each name (here
    // when the configuration is loaded)
    for (auto &fp : fans_) {
        Fan *f = fp.get();
        if (!f->heater_fan)
            continue;
        f->heaters.clear();
        for (const auto &n : f->heater_names) {
            Heater *h = lookup_heater(n);
            if (!h) {
                *err = "Unknown heater '" + n + "'";
                return false;
            }
            f->heaters.push_back(h);
        }
    }
    return true;
}

int
Printer::fan_apply_speed(Fan &f, double print_time, double value,
                         double *next_min_time)
{
    // Fan._apply_speed()
    if (value < f.off_below)
        value = 0.;
    value = std::max(0., std::min(f.max_power, value * f.max_power));
    if (value == f.last_fan_value)
        return OutputPin::DISCARD;
    if (f.enable) {
        f.enable->direct_send = f.pwm->direct_send;
        if (value > 0 && f.last_fan_value == 0)
            output_pin_send(*f.enable, print_time, 1.);
        else if (value == 0 && f.last_fan_value > 0)
            output_pin_send(*f.enable, print_time, 0.);
    }
    if (value && f.kick_start_time
        && (!f.last_fan_value || value - f.last_fan_value > .5)) {
        // Run fan at full speed for specified kick_start_time
        f.last_req_value = value;
        f.last_fan_value = f.max_power;
        output_pin_send(*f.pwm, print_time, f.max_power);
        *next_min_time = print_time + f.kick_start_time;
        return OutputPin::REPEAT;
    }
    f.last_fan_value = f.last_req_value = value;
    output_pin_send(*f.pwm, print_time, value);
    return OutputPin::NORMAL;
}

void
Printer::fan_request_restart(double print_time)
{
    // Fan._handle_request_restart()
    for (auto &f : fans_)
        output_pin_async_request(*f->pwm, 0., print_time);
}

void
Printer::heater_fans_ready()
{
    // PrinterHeaterFan.handle_ready(): check the heaters every second
    for (auto &fp : fans_) {
        Fan *f = fp.get();
        if (!f->heater_fan || f->timer)
            continue;
        f->timer = timers_.register_timer([this, f](double eventtime) {
            // PrinterHeaterFan.callback()
            double speed = 0.;
            for (Heater *h : f->heaters) {
                double cur, target;
                heater_get_temp(*h, eventtime, &cur, &target);
                if (target || cur > f->heater_temp)
                    speed = f->fan_speed;
            }
            if (speed != f->last_speed) {
                f->last_speed = speed;
                // Fan.set_speed(): at the toolhead's last move time
                output_pin_queue_gcode_request(*f->pwm, speed);
            }
            return eventtime + 1.;
        }, monotonic() + 0.100);
    }
}

} // namespace kl
