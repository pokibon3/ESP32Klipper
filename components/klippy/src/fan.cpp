// Print cooling fan: extras/fan.py ([fan], M106/M107).  The fan's PWM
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

bool
Printer::load_fan(std::set<std::string> *handled, std::string *err)
{
    if (!config_.has_section("fan"))
        return true;
    set_section_order("fan");
    ConfigSection sec = config_.getsection("fan");
    auto f = std::make_unique<Fan>();
    f->name = "fan";
    f->max_power = sec.getfloat("max_power", 1., NAN, 1., 0.);
    f->kick_start_time = sec.getfloat("kick_start_time", 0.1, 0.);
    f->off_below = sec.getfloat("off_below", 0., 0., 1.);
    double cycle_time = sec.getfloat("cycle_time", 0.010, NAN, NAN, 0.);
    bool hardware_pwm = sec.getboolean("hardware_pwm", false);
    double shutdown_speed = sec.getfloat("shutdown_speed", 0., 0., 1.);
    if (sec.has("tachometer_pin")) {
        *err = "tachometer_pin is not supported yet ([fan])";
        return false;
    }

    // ppins.setup_pin('pwm', pin)
    auto pwm = std::make_unique<OutputPin>();
    pwm->name = "fan";
    if (!lookup_pin(sec.get("pin"), true, false, nullptr, &pwm->pin, err))
        return false;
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
        return false;
    }
    pwm->se = mq_->allocate_syncemitter("fan", false);
    f->pwm = pwm.get();
    // GCodeRequestQueue(config, mcu, self._apply_speed); the PWM pin is set
    // up before the enable pin, as in fan.py
    pwm->apply = [this](double pt, double value, double *next_min_time) {
        return (OutputPin::Action)fan_apply_speed(pt, value, next_min_time);
    };
    output_pin_setup_queue(*pwm);

    if (sec.has("enable_pin")) {
        // ppins.setup_pin('digital_out', enable_pin): no queue of its
        // own, set from the fan's request callback
        auto en = std::make_unique<OutputPin>();
        en->name = "fan enable_pin";
        if (!lookup_pin(sec.get("enable_pin"), true, false, nullptr, &en->pin,
                        err))
            return false;
        en->is_pwm = false;
        if (en->pin.invert) {
            en->start_value = 1.;
            en->shutdown_value = 1.;
        }
        en->se = mq_->allocate_syncemitter("fan enable_pin", false);
        OutputPin *ep = en.get();
        reserved_move_slots_++;
        mcu_.register_config_callback([this, ep] { output_pin_config(*ep); });
        f->enable = ep;
        fan_pins_.push_back(std::move(en));
    }

    fan_pins_.push_back(std::move(pwm));
    fan_ = std::move(f);

    // PrinterFan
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

int
Printer::fan_apply_speed(double print_time, double value,
                         double *next_min_time)
{
    // Fan._apply_speed()
    Fan &f = *fan_;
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
    if (fan_)
        output_pin_async_request(*fan_->pwm, 0., print_time);
}

} // namespace kl
