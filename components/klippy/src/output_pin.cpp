// Output pins: extras/output_pin.py ([output_pin], SET_PIN) and
// extras/pwm_tool.py ([pwm_tool]).
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "klippy/printer.hpp"
#include "printer_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "klippy_lite/platform.hpp"

namespace kl {

bool
Printer::load_output_pin(ConfigSection sec, bool pwm_tool, std::string *err)
{
    // pwm_tool.py PrinterOutputPin (soft PWM through the motion queue)
    auto op = std::make_unique<OutputPin>();
    op->name = sec.get_name().substr(sec.get_name().find(' ') + 1);
    op->pwm_tool = pwm_tool;
    if (!parse_pin(sec.get("pin"), true, false, &op->pin, err))
        return false;
    if (sec.getboolean("hardware_pwm", false)) {
        *err = "hardware_pwm is not supported yet (" + sec.get_name() + ")";
        return false;
    }
    if (!pwm_tool)
        op->is_pwm = sec.getboolean("pwm", false);
    if (op->is_pwm) {
        op->cycle_time = sec.getfloat("cycle_time", 0.100, NAN, 3., 0.);
        op->scale = sec.getfloat("scale", 1., NAN, NAN, 0.);
    }
    if (pwm_tool) {
        op->max_duration = sec.getfloat("maximum_mcu_duration", 0., 0., 3.);
        if (op->max_duration > 0. && op->max_duration < 0.5) {
            *err = "maximum_mcu_duration must be at least 0.5 or 0";
            return false;
        }
    }
    op->last_value = sec.getfloat("value", 0., 0., op->scale) / op->scale;
    double shutdown = sec.getfloat("shutdown_value", 0., 0., op->scale)
                      / op->scale;
    double start = op->last_value;
    if (op->pin.invert) {
        start = 1. - start;
        shutdown = 1. - shutdown;
    }
    op->start_value = std::max(0., std::min(1., start));
    op->shutdown_value = std::max(0., std::min(1., shutdown));
    if (op->max_duration > 0. && op->start_value != op->shutdown_value) {
        *err = "Pin with max duration must have start value equal to"
               " shutdown value";
        return false;
    }
    if (op->shutdown_value != 0. && op->shutdown_value != 1.) {
        *err = "shutdown value must be 0.0 or 1.0 on soft pwm";
        return false;
    }
    op->oid = mcu_.create_oid();
    op->se = mq_->allocate_syncemitter(sec.get_name().c_str(), false);
    OutputPin *p = op.get();
    if (!pwm_tool) {
        // output_pin.py: MCU_digital_out / MCU_pwm with a GCodeRequestQueue
        reserved_move_slots_++; // mcu.request_move_queue_slot()
        mcu_.register_config_callback([this, p] {
            mcu_.add_config_cmd(fmt("config_digital_out oid=%d pin=%s"
                                    " value=%d default_value=%d"
                                    " max_duration=0", p->oid,
                                    p->pin.pin.c_str(), p->start_value >= 1.,
                                    p->shutdown_value >= .5));
            if (p->is_pwm) {
                double pt = mcu_.estimated_print_time(monotonic());
                p->last_clock = mcu_.print_time_to_clock(pt + 0.200);
                int64_t cycle_ticks = mcu_.seconds_to_clock(p->cycle_time);
                mcu_.add_config_cmd(fmt("set_digital_out_pwm_cycle oid=%d"
                                        " cycle_ticks=%d", p->oid,
                                        (int)cycle_ticks));
                p->pwm_max = (double)cycle_ticks;
                mcu_.add_config_cmd(fmt("queue_digital_out oid=%d clock=%u"
                                        " on_ticks=%d", p->oid,
                                        (unsigned)(p->last_clock
                                                   & 0xffffffff),
                                        (int)(p->start_value * p->pwm_max
                                              + .5)), true);
            } else {
                p->pwm_max = 1.;
            }
            p->set_cmd_tag = mcu_.command_tag(
                "queue_digital_out oid=%c clock=%u on_ticks=%u");
        });
        mq_->register_flush_callback(
            [this, p](double must_flush_time, double) {
                output_pin_flush(*p, must_flush_time);
            }, false);
        gcode_.register_mux_command(
            "SET_PIN", "PIN", op->name,
            [this, p](GCodeCommand &g, std::string *err) {
                double value;
                if (!g.get_float("VALUE", &value, err, nullptr, 0., p->scale))
                    return false;
                value /= p->scale;
                if (!p->is_pwm && value != 0. && value != 1.) {
                    *err = "Invalid pin value";
                    return false;
                }
                // GCodeRequestQueue.queue_gcode_request()
                toolhead_->register_lookahead_callback(
                    [this, p, value](double pt) {
                        p->rqueue.emplace_back(pt, value);
                        mq_->note_mcu_movequeue_activity(pt, false);
                    });
                return true;
            },
            "Set the value of an output pin");
        output_pins_.push_back(std::move(op));
        return true;
    }
    mcu_.register_config_callback([this, p] {
        // MCU_queued_pwm._build_config()
        double pt = mcu_.estimated_print_time(monotonic());
        p->last_clock = mcu_.print_time_to_clock(pt + 0.200);
        int64_t cycle_ticks = mcu_.seconds_to_clock(p->cycle_time);
        int64_t duration_ticks = mcu_.seconds_to_clock(p->max_duration);
        mcu_.add_config_cmd(fmt("config_digital_out oid=%d pin=%s value=%d"
                                " default_value=%d max_duration=%d", p->oid,
                                p->pin.pin.c_str(), p->start_value >= 1.,
                                p->shutdown_value >= .5, (int)duration_ticks));
        p->default_value = (int64_t)(p->shutdown_value >= .5) * cycle_ticks;
        mcu_.add_config_cmd(fmt("set_digital_out_pwm_cycle oid=%d"
                                " cycle_ticks=%d", p->oid, (int)cycle_ticks));
        p->pwm_max = (double)cycle_ticks;
        p->last_pwm = (int64_t)(p->start_value * p->pwm_max + .5);
        mcu_.add_config_cmd(fmt("queue_digital_out oid=%d clock=%u on_ticks=%d",
                                p->oid, (unsigned)(p->last_clock & 0xffffffff),
                                (int)p->last_pwm), true);
        p->set_cmd_tag = mcu_.command_tag(
            "queue_digital_out oid=%c clock=%u on_ticks=%u");
    });
    gcode_.register_mux_command(
        "SET_PIN", "PIN", op->name,
        [this, p](GCodeCommand &g, std::string *err) {
            double value;
            if (!g.get_float("VALUE", &value, err, nullptr, 0., p->scale))
                return false;
            value /= p->scale;
            toolhead_->register_lookahead_callback([this, p, value](double pt) {
                if (value == p->last_value)
                    return;
                pt = std::max(pt, p->last_print_time);
                // MCU_queued_pwm.set_pwm()
                uint64_t clock = (uint64_t)mcu_.print_time_to_clock(pt);
                double v = p->pin.invert ? 1. - value : value;
                int64_t pwm = (int64_t)(std::max(0., std::min(1., v))
                                        * p->pwm_max + .5);
                p->last_clock = clock = std::max(p->last_clock, clock);
                p->last_pwm = pwm;
                uint32_t data[4] = {(uint32_t)p->set_cmd_tag, (uint32_t)p->oid,
                                    (uint32_t)(clock & 0xffffffff),
                                    (uint32_t)pwm};
                syncemitter_queue_msg(p->se, clock, data, 4);
                mq_->note_mcu_movequeue_activity(
                    clock / mcu_.mcu_freq(), false);
                p->last_value = value;
                p->last_print_time = pt;
            });
            return true;
        },
        "Set the value of an output pin");
    output_pins_.push_back(std::move(op));
    return true;
}

void
Printer::output_pin_flush(OutputPin &p, double must_flush_time)
{
    // output_pin.py GCodeRequestQueue._flush_notification() and
    // PrinterOutputPin._set_pin()
    const double min_sched_time = 0.100; // mcu.py MIN_SCHEDULE_TIME
    auto &rq = p.rqueue;
    while (!rq.empty()) {
        double next_time = std::max(rq[0].first, p.next_min_flush_time);
        if (next_time > must_flush_time)
            return;
        // Skip requests that have been overridden with a following request
        size_t pos = 0;
        while (pos + 1 < rq.size() && rq[pos + 1].first <= next_time)
            pos++;
        double value = rq[pos].second;
        rq.erase(rq.begin(), rq.begin() + pos + 1);
        if (value == p.last_value)
            continue; // "discard"
        p.last_value = value;
        uint64_t clock = (uint64_t)mcu_.print_time_to_clock(next_time);
        double v = p.pin.invert ? 1. - value : value;
        int64_t out = (int64_t)(std::max(0., std::min(1., v)) * p.pwm_max
                                + .5);
        p.last_clock = clock;
        p.last_pwm = out;
        uint32_t data[4] = {(uint32_t)p.set_cmd_tag, (uint32_t)p.oid,
                            (uint32_t)(clock & 0xffffffff), (uint32_t)out};
        syncemitter_queue_msg(p.se, clock, data, 4);
        p.next_min_flush_time = std::max(p.next_min_flush_time,
                                         next_time + min_sched_time);
        // Ensure following queue items are flushed
        mq_->note_mcu_movequeue_activity(p.next_min_flush_time, false);
    }
}

} // namespace kl
