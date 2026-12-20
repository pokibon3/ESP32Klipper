// Servos: extras/servo.py ([servo <name>], SET_SERVO).  A 50 Hz software
// PWM through the [output_pin] request queue; a new pulse width starts at
// the next PWM cycle (MCU_pwm.next_aligned_print_time()), so that no pulse
// is cut short.
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "klippy/printer.hpp"
#include "printer_internal.hpp"

#include <algorithm>
#include <cmath>

namespace kl {

static constexpr double SERVO_SIGNAL_PERIOD = 0.020;
static constexpr double RESCHEDULE_SLACK = 0.000500;

double
Printer::Servo::pwm_from_angle(double angle) const
{
    angle = std::max(0., std::min(max_angle, angle));
    double width = min_width + angle * angle_to_width;
    return width * width_to_value;
}

double
Printer::Servo::pwm_from_pulse_width(double width) const
{
    if (width)
        width = std::max(min_width, std::min(max_width, width));
    return width * width_to_value;
}

bool
Printer::load_servos(std::set<std::string> *handled, std::string *err,
                     const std::string &only)
{
    for (const auto &sname : config_.sections()) {
        if (sname.compare(0, 6, "servo ") != 0
            || (!only.empty() && sname != only))
            continue;
        ConfigSection sec = config_.getsection(sname);
        set_section_order(sname);
        auto s = std::make_unique<Servo>();
        s->name = sname.substr(6);
        s->min_width = sec.getfloat("minimum_pulse_width", .001, NAN, NAN, 0.,
                                    SERVO_SIGNAL_PERIOD);
        s->max_width = sec.getfloat("maximum_pulse_width", .002, NAN, NAN,
                                    s->min_width, SERVO_SIGNAL_PERIOD);
        s->max_angle = sec.getfloat("maximum_servo_angle", 180.);
        s->angle_to_width = (s->max_width - s->min_width) / s->max_angle;
        s->width_to_value = 1. / SERVO_SIGNAL_PERIOD;
        double initial_pwm;
        if (sec.has("initial_angle")) {
            initial_pwm = s->pwm_from_angle(
                sec.getfloat("initial_angle", 0., 0., 360.));
        } else {
            double iwidth = sec.getfloat("initial_pulse_width", 0., 0.,
                                         s->max_width);
            initial_pwm = s->pwm_from_pulse_width(iwidth);
        }

        // ppins.setup_pin('pwm', pin): max_duration 0, 20 ms cycle,
        // setup_start_value(initial_pwm, 0.)
        auto pin = std::make_unique<OutputPin>();
        pin->name = sname;
        if (!lookup_pin(sec.get("pin"), true, false, nullptr, &pin->pin, err))
            return false;
        pin->is_pwm = true;
        pin->cycle_time = SERVO_SIGNAL_PERIOD;
        double start = initial_pwm, shutdown = 0.;
        if (pin->pin.invert) {
            start = 1. - start;
            shutdown = 1. - shutdown;
        }
        pin->start_value = std::max(0., std::min(1., start));
        pin->shutdown_value = std::max(0., std::min(1., shutdown));
        pin->mcu_last_value = pin->start_value;
        pin->last_value = 0.; // PrinterServo.last_value
        pin->se = mq_->allocate_syncemitter(sname.c_str(), false);
        OutputPin *p = pin.get();
        // GCodeRequestQueue(config, mcu, self._set_pwm)
        p->apply = [this, p](double pt, double value, double *next_min) {
            // PrinterServo._set_pwm()
            if (value == p->last_value)
                return OutputPin::DISCARD;
            double aligned = output_pin_aligned_time(*p, pt,
                                                     RESCHEDULE_SLACK);
            if (aligned > pt + RESCHEDULE_SLACK) {
                *next_min = aligned;
                return OutputPin::RESCHEDULE;
            }
            p->last_value = value;
            output_pin_send(*p, aligned, value);
            return OutputPin::NORMAL;
        };
        output_pin_setup_queue(*p);
        s->pin = std::move(pin);
        Servo *sp = s.get();
        gcode_.register_mux_command(
            "SET_SERVO", "SERVO", s->name,
            [this, sp](GCodeCommand &g, std::string *e) {
                double value;
                if (g.has("WIDTH")) {
                    double width;
                    if (!g.get_float("WIDTH", &width, e))
                        return false;
                    value = sp->pwm_from_pulse_width(width);
                } else {
                    double angle;
                    if (!g.get_float("ANGLE", &angle, e))
                        return false;
                    value = sp->pwm_from_angle(angle);
                }
                output_pin_queue_gcode_request(*sp->pin, value);
                return true;
            }, "Set servo angle");
        servos_.push_back(std::move(s));
        handled->insert(sname);
    }
    return true;
}

double
Printer::output_pin_aligned_time(OutputPin &p, double print_time,
                                 double allow_early)
{
    // MCU_pwm.next_aligned_print_time()
    // Filter cases where there is no need to sync anything
    if (p.hardware_pwm)
        return print_time;
    if (p.mcu_last_value == 1. || p.mcu_last_value == 0.)
        return print_time;
    // Simplify the calling and allow scheduling slightly earlier
    double req_ptime = print_time - std::min(allow_early,
                                             0.5 * p.cycle_time);
    int64_t cycle_ticks = mcu_.seconds_to_clock(p.cycle_time);
    int64_t req_clock = mcu_.print_time_to_clock(req_ptime);
    int64_t last_clock = (int64_t)p.last_clock;
    // Python's // rounds down
    int64_t num = req_clock - last_clock + cycle_ticks - 1;
    int64_t pulses = num / cycle_ticks;
    if (num % cycle_ticks != 0 && (num < 0) != (cycle_ticks < 0))
        pulses--;
    int64_t next_clock = last_clock + pulses * cycle_ticks;
    return next_clock / mcu_.mcu_freq();
}

} // namespace kl
