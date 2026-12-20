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
    set_section_order(sec.get_name());
    auto op = std::make_unique<OutputPin>();
    op->name = sec.get_name().substr(sec.get_name().find(' ') + 1);
    op->pwm_tool = pwm_tool;
    if (!lookup_pin(sec.get("pin"), true, false, nullptr, &op->pin, err))
        return false;
    if (pwm_tool) {
        // pwm_tool.py PrinterOutputPin.__init__ (this order)
        op->cycle_time = sec.getfloat("cycle_time", 0.100, NAN, 3., 0.);
        op->hardware_pwm = sec.getboolean("hardware_pwm", false);
    } else {
        op->hardware_pwm = sec.getboolean("hardware_pwm", false);
    }
    if (!pwm_tool)
        op->is_pwm = sec.getboolean("pwm", false);
    if (op->is_pwm) {
        if (!pwm_tool)
            op->cycle_time = sec.getfloat("cycle_time", 0.100, NAN, 3., 0.);
        op->scale = sec.getfloat("scale", 1., NAN, NAN, 0.);
    }
    if (pwm_tool)
        op->max_duration = sec.getfloat("maximum_mcu_duration", 0., .500, 3.);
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
    if (!op->hardware_pwm && op->shutdown_value != 0.
        && op->shutdown_value != 1.) {
        *err = "shutdown value must be 0.0 or 1.0 on soft pwm";
        return false;
    }
    if (pwm_tool)
        op->oid = mcu_.create_oid(); // pwm_tool.py: when set up
    op->se = mq_->allocate_syncemitter(sec.get_name().c_str(), false);
    OutputPin *p = op.get();
    if (!pwm_tool) {
        // output_pin.py: MCU_digital_out / MCU_pwm with a GCodeRequestQueue
        output_pin_setup_queue(*p);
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
                output_pin_queue_gcode_request(*p, value);
                return true;
            },
            "Set the value of an output pin");
        output_pins_.push_back(std::move(op));
        return true;
    }
    mcu_.register_config_callback([this, p] { queued_pwm_config(*p); });
    gcode_.register_mux_command(
        "SET_PIN", "PIN", op->name,
        [this, p](GCodeCommand &g, std::string *err) {
            double value;
            if (!g.get_float("VALUE", &value, err, nullptr, 0., p->scale))
                return false;
            value /= p->scale;
            toolhead_->register_lookahead_callback([this, p, value](double pt) {
                // PrinterOutputPin._set_pin()
                if (value == p->last_value)
                    return;
                pt = std::max(pt, p->last_print_time);
                queued_pwm_set(*p, pt, value);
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
Printer::output_pin_setup_queue(OutputPin &p)
{
    OutputPin *pp = &p;
    reserved_move_slots_++; // mcu.request_move_queue_slot()
    mcu_.register_config_callback([this, pp] { output_pin_config(*pp); });
    mq_->register_flush_callback(
        [this, pp](double must_flush_time, double) {
            output_pin_flush(*pp, must_flush_time);
        }, false);
}

void
Printer::output_pin_config(OutputPin &p)
{
    // MCU_pwm._build_config() / MCU_digital_out._build_config(), with
    // max_duration 0 (output_pin.py and fan.py set it so).  The oid is
    // made here, as Klipper does (in the order the pins were set up), so
    // the oids match Klipper's (an ADC's query slot depends on its oid)
    if (p.oid < 0)
        p.oid = mcu_.create_oid();
    if (p.is_pwm && p.hardware_pwm) {
        double pt = mcu_.estimated_print_time(monotonic());
        p.last_clock = mcu_.print_time_to_clock(pt + 0.200);
        int64_t cycle_ticks = mcu_.seconds_to_clock(p.cycle_time);
        p.pwm_max = mcu_.parser().get_constant_float("PWM_MAX");
        mcu_.add_config_cmd(fmt("config_pwm_out oid=%d pin=%s cycle_ticks=%d"
                                " value=%d default_value=%d max_duration=0",
                                p.oid, p.pin.pin.c_str(), (int)cycle_ticks,
                                (int)(p.start_value * p.pwm_max),
                                (int)(p.shutdown_value * p.pwm_max)));
        int svalue = (int)(p.start_value * p.pwm_max + 0.5);
        mcu_.add_config_cmd(fmt("queue_pwm_out oid=%d clock=%u value=%d",
                                p.oid, (unsigned)(p.last_clock & 0xffffffff),
                                svalue), false, true);
        p.set_cmd = "queue_pwm_out oid=%c clock=%u value=%hu";
        p.set_cmd_tag = mcu_.command_tag(p.set_cmd);
        return;
    }
    mcu_.add_config_cmd(fmt("config_digital_out oid=%d pin=%s"
                            " value=%d default_value=%d"
                            " max_duration=0", p.oid,
                            p.pin.pin.c_str(), p.start_value >= 1.,
                            p.shutdown_value >= .5));
    if (p.is_pwm) {
        double pt = mcu_.estimated_print_time(monotonic());
        p.last_clock = mcu_.print_time_to_clock(pt + 0.200);
        int64_t cycle_ticks = mcu_.seconds_to_clock(p.cycle_time);
        mcu_.add_config_cmd(fmt("set_digital_out_pwm_cycle oid=%d"
                                " cycle_ticks=%d", p.oid, (int)cycle_ticks));
        p.pwm_max = (double)cycle_ticks;
        mcu_.add_config_cmd(fmt("queue_digital_out oid=%d clock=%u"
                                " on_ticks=%d", p.oid,
                                (unsigned)(p.last_clock & 0xffffffff),
                                (int)(p.start_value * p.pwm_max + .5)), true);
    } else {
        p.pwm_max = 1.;
    }
    p.set_cmd = "queue_digital_out oid=%c clock=%u on_ticks=%u";
    p.set_cmd_tag = mcu_.command_tag(p.set_cmd);
}

void
Printer::output_pin_send(OutputPin &p, double print_time, double value)
{
    // MCU_pwm.set_pwm() / MCU_digital_out.set_digital().  Klipper sends it
    // on a command queue; here it goes with the moves (the motion queue
    // flushes it), except outside the request queue's flushes
    // (send_async_request: direct_send), when no flush may follow.
    uint64_t clock = (uint64_t)mcu_.print_time_to_clock(print_time);
    double v = p.pin.invert ? 1. - value : value;
    int64_t out = (int64_t)(std::max(0., std::min(1., v)) * p.pwm_max + .5);
    uint64_t minclock = p.last_clock;
    p.last_clock = clock;
    p.last_pwm = out;
    p.mcu_last_value = v;
    if (p.direct_send) {
        const MsgFormat *f = mcu_.lookup_command(p.set_cmd);
        std::vector<uint8_t> cmd;
        std::string err;
        if (f && mcu_.parser().encode(*f, {p.oid,
                                           (uint32_t)(clock & 0xffffffff),
                                           (int)out}, &cmd, &err))
            mcu_.serial().raw_send(cmd, minclock, clock, nullptr);
        return;
    }
    uint32_t data[4] = {(uint32_t)p.set_cmd_tag, (uint32_t)p.oid,
                        (uint32_t)(clock & 0xffffffff), (uint32_t)out};
    syncemitter_queue_msg(p.se, clock, data, 4);
}

void
Printer::output_pin_queue_gcode_request(OutputPin &p, double value)
{
    // GCodeRequestQueue.queue_gcode_request(): at the print time of the
    // moves queued before it
    OutputPin *pp = &p;
    toolhead_->register_lookahead_callback([this, pp, value](double pt) {
        pp->rqueue.emplace_back(pt, value);
        mq_->note_mcu_movequeue_activity(pt, false);
    });
}

void
Printer::output_pin_flush(OutputPin &p, double must_flush_time)
{
    // GCodeRequestQueue._flush_notification()
    const double min_sched_time = 0.100; // mcu.py MIN_SCHEDULE_TIME
    auto &rq = p.rqueue;
    while (!rq.empty()) {
        double next_time = std::max(rq[0].first, p.next_min_flush_time);
        if (next_time > must_flush_time)
            return;
        // Skip requests that have been overridden with a following request
        long pos = 0;
        while (pos + 1 < (long)rq.size() && rq[pos + 1].first <= next_time)
            pos++;
        double value = rq[pos].second;
        // Invoke callback for the request
        double next_min_time = 0.;
        OutputPin::Action action;
        if (p.apply) {
            action = p.apply(next_time, value, &next_min_time);
        } else {
            action = p.set_pin(value);
            if (action == OutputPin::NORMAL)
                output_pin_send(p, next_time, value);
        }
        if (action != OutputPin::NORMAL) {
            // Handle special cases
            p.next_min_flush_time = std::max(p.next_min_flush_time,
                                             next_min_time);
            if (action == OutputPin::DISCARD) {
                rq.erase(rq.begin(), rq.begin() + pos + 1);
                continue;
            }
            if (action == OutputPin::RESCHEDULE) {
                rq.erase(rq.begin(), rq.begin() + pos);
                continue;
            }
            if (action == OutputPin::REPEAT)
                pos -= 1;
        }
        rq.erase(rq.begin(), rq.begin() + pos + 1);
        p.next_min_flush_time = std::max(p.next_min_flush_time,
                                         next_time + min_sched_time);
        // Ensure following queue items are flushed
        mq_->note_mcu_movequeue_activity(p.next_min_flush_time, false);
    }
}

void
Printer::output_pin_async_request(OutputPin &p, double value,
                                  double print_time)
{
    // GCodeRequestQueue.send_async_request() (print_time given)
    const double min_sched_time = 0.100;
    for (;;) {
        double next_time = std::max(print_time, p.next_min_flush_time);
        // Invoke callback for the request
        double next_min_time = 0.;
        OutputPin::Action action;
        p.direct_send = true;
        if (p.apply) {
            action = p.apply(next_time, value, &next_min_time);
        } else {
            action = p.set_pin(value);
            if (action == OutputPin::NORMAL)
                output_pin_send(p, next_time, value);
        }
        p.direct_send = false;
        if (action != OutputPin::NORMAL) {
            p.next_min_flush_time = std::max(p.next_min_flush_time,
                                             next_min_time);
            if (action == OutputPin::DISCARD)
                break;
            if (action == OutputPin::RESCHEDULE)
                continue;
        }
        p.next_min_flush_time = std::max(p.next_min_flush_time,
                                         next_time + min_sched_time);
        if (action != OutputPin::REPEAT)
            break;
    }
}

} // namespace kl

namespace kl {

/****************************************************************
 * MCU_queued_pwm (pwm_tool.py)
 ****************************************************************/

void
Printer::queued_pwm_config(OutputPin &p)
{
    // MCU_queued_pwm._build_config()
    double pt = mcu_.estimated_print_time(monotonic());
    p.last_clock = mcu_.print_time_to_clock(pt + 0.200);
    int64_t cycle_ticks = mcu_.seconds_to_clock(p.cycle_time);
    p.duration_ticks = mcu_.seconds_to_clock(p.max_duration);
    if (p.duration_ticks) {
        OutputPin *pp = &p;
        mq_->register_flush_callback(
            [this, pp](double must_flush_time, double) {
                // _flush_notification()
                queued_pwm_intermediate(
                    *pp, mcu_.print_time_to_clock(must_flush_time));
            }, false);
    }
    if (p.hardware_pwm) {
        p.pwm_max = mcu_.parser().get_constant_float("PWM_MAX");
        p.default_value = (int64_t)(p.shutdown_value * p.pwm_max);
        mcu_.add_config_cmd(fmt("config_pwm_out oid=%d pin=%s cycle_ticks=%d"
                                " value=%d default_value=%d max_duration=%d",
                                p.oid, p.pin.pin.c_str(), (int)cycle_ticks,
                                (int)(p.start_value * p.pwm_max),
                                (int)p.default_value, (int)p.duration_ticks));
        p.last_pwm = (int64_t)(p.start_value * p.pwm_max + 0.5);
        mcu_.add_config_cmd(fmt("queue_pwm_out oid=%d clock=%u value=%d",
                                p.oid, (unsigned)(p.last_clock & 0xffffffff),
                                (int)p.last_pwm),
                            false, true);
        p.set_cmd_tag = mcu_.command_tag("queue_pwm_out oid=%c clock=%u"
                                         " value=%hu");
        return;
    }
    // Software PWM
    mcu_.add_config_cmd(fmt("config_digital_out oid=%d pin=%s value=%d"
                            " default_value=%d max_duration=%d", p.oid,
                            p.pin.pin.c_str(), p.start_value >= 1.,
                            p.shutdown_value >= .5, (int)p.duration_ticks));
    p.default_value = (int64_t)(p.shutdown_value >= .5) * cycle_ticks;
    mcu_.add_config_cmd(fmt("set_digital_out_pwm_cycle oid=%d"
                            " cycle_ticks=%d", p.oid, (int)cycle_ticks));
    p.pwm_max = (double)cycle_ticks;
    p.last_pwm = (int64_t)(p.start_value * p.pwm_max + .5);
    mcu_.add_config_cmd(fmt("queue_digital_out oid=%d clock=%u on_ticks=%d",
                            p.oid, (unsigned)(p.last_clock & 0xffffffff),
                            (int)p.last_pwm), true);
    p.set_cmd_tag = mcu_.command_tag(
        "queue_digital_out oid=%c clock=%u on_ticks=%u");
}

void
Printer::queued_pwm_send_update(OutputPin &p, uint64_t clock, int64_t val)
{
    // MCU_queued_pwm._send_update()
    p.last_clock = clock = std::max(p.last_clock, clock);
    p.last_pwm = val;
    uint32_t data[4] = {(uint32_t)p.set_cmd_tag, (uint32_t)p.oid,
                        (uint32_t)(clock & 0xffffffff), (uint32_t)val};
    syncemitter_queue_msg(p.se, clock, data, 4);
    // Notify toolhead so that it will flush this update
    uint64_t wakeclock = clock;
    if (p.last_pwm != p.default_value)
        wakeclock += p.duration_ticks; // Continue flushing to resend time
    mq_->note_mcu_movequeue_activity(wakeclock / mcu_.mcu_freq(), false);
}

void
Printer::queued_pwm_intermediate(OutputPin &p, uint64_t clock)
{
    // MCU_queued_pwm._gen_intermediate_updates()
    if (p.last_pwm == p.default_value)
        return;
    while (clock >= p.last_clock + (uint64_t)p.duration_ticks)
        queued_pwm_send_update(p, p.last_clock + p.duration_ticks, p.last_pwm);
}

void
Printer::queued_pwm_set(OutputPin &p, double print_time, double value)
{
    // MCU_queued_pwm.set_pwm()
    uint64_t clock = (uint64_t)mcu_.print_time_to_clock(print_time);
    if (p.pin.invert)
        value = 1. - value;
    int64_t v = (int64_t)(std::max(0., std::min(1., value)) * p.pwm_max + .5);
    if (p.duration_ticks)
        queued_pwm_intermediate(p, clock - 1);
    queued_pwm_send_update(p, clock, v);
}

} // namespace kl
