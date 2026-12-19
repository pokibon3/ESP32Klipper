// Idle timeout: extras/idle_timeout.py.  Always loaded (toolhead.py
// add_printer_objects), [idle_timeout] only changes its options: after
// `timeout` seconds without moves the `gcode` runs (by default heaters off
// and M84).
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "klippy/printer.hpp"
#include "printer_internal.hpp"

#include <algorithm>
#include <cmath>

namespace kl {

static const char *DEFAULT_IDLE_GCODE = "\n"
    "{% if 'heaters' in printer %}\n"
    "   TURN_OFF_HEATERS\n"
    "{% endif %}\n"
    "M84\n";

static constexpr double PIN_MIN_TIME = 0.100;
static constexpr double READY_TIMEOUT = .500;

bool
Printer::load_idle_timeout(std::set<std::string> *handled, std::string *err)
{
    idle_ = std::make_unique<IdleTimeout>();
    std::string gcode = DEFAULT_IDLE_GCODE;
    if (config_.has_section("idle_timeout")) {
        ConfigSection sec = config_.getsection("idle_timeout");
        idle_->timeout = sec.getfloat("timeout", 600., NAN, NAN, 0.);
        gcode = sec.get("gcode", DEFAULT_IDLE_GCODE);
        handled->insert("idle_timeout");
    }
    if (!idle_->tmpl.parse(gcode, err)) {
        *err = "[idle_timeout] " + *err;
        return false;
    }
    gcode_.register_command("SET_IDLE_TIMEOUT", [this](GCodeCommand &g,
                                                       std::string *e) {
        double timeout;
        if (!g.get_float("TIMEOUT", &timeout, e, &idle_->timeout, NAN, NAN,
                         0.))
            return false;
        idle_->timeout = timeout;
        gcode_.respond_info(fmt("idle_timeout: Timeout set to %.2f s",
                                timeout));
        if (idle_->state == "Ready")
            timers_.update_timer(idle_->timer, monotonic() + timeout);
        return true;
    }, "Set the idle timeout in seconds");
    return true;
}

void
Printer::idle_timeout_ready()
{
    // handle_ready()
    if (!idle_ || idle_->timer)
        return;
    idle_->timer = timers_.register_timer([this](double eventtime) {
        return idle_timeout_handler(eventtime);
    });
    toolhead_->sync_print_time = [this](double est_print_time,
                                        double print_time) {
        // toolhead.py sends (curtime, est_print_time, print_time) to
        // handle_sync_print_time(curtime, print_time, est_print_time):
        // the two times arrive swapped, and Klipper uses them that way
        idle_sync_print_time(monotonic(), est_print_time, print_time);
    };
}

void
Printer::idle_sync_print_time(double curtime, double print_time,
                              double est_print_time)
{
    IdleTimeout &it = *idle_;
    if (it.state == "Printing")
        return;
    // Transition to "printing" state
    it.state = "Printing";
    it.last_print_start_systime = curtime;
    double check_time = READY_TIMEOUT + print_time - est_print_time;
    timers_.update_timer(it.timer, curtime + check_time);
    (void)PIN_MIN_TIME; // idle_timeout:printing (no listeners yet)
}

double
Printer::idle_transition_idle_state(double eventtime)
{
    IdleTimeout &it = *idle_;
    it.state = "Printing";
    std::string err;
    if (!run_template(it.tmpl, "idle_timeout:gcode", {}, &err)) {
        gcode_.respond_raw("!! idle timeout gcode execution: " + err);
        it.state = "Ready";
        return eventtime + 1.;
    }
    it.state = "Idle";
    // idle_timeout:idle (no listeners yet)
    return TimerList::NEVER;
}

double
Printer::idle_check_idle_timeout(double eventtime)
{
    IdleTimeout &it = *idle_;
    // Make sure toolhead class isn't busy
    double print_time = toolhead_->print_time();
    double est_print_time = mcu_.estimated_print_time(eventtime);
    double idle_time = est_print_time - print_time;
    if (!toolhead_->lookahead_empty() || idle_time < 1.)
        // Toolhead is busy
        return eventtime + it.timeout;
    if (idle_time < it.timeout)
        // Wait for idle timeout
        return eventtime + it.timeout - idle_time;
    if (gcode_.in_script_depth())
        // Gcode class busy
        return eventtime + 1.;
    // Idle timeout has elapsed
    return idle_transition_idle_state(eventtime);
}

double
Printer::idle_timeout_handler(double eventtime)
{
    IdleTimeout &it = *idle_;
    if (!shutdown_msg_.empty() || mcu_.is_shutdown())
        return TimerList::NEVER;
    if (it.state == "Ready")
        return idle_check_idle_timeout(eventtime);
    // Check if need to transition to "ready" state
    double print_time = toolhead_->print_time();
    double est_print_time = mcu_.estimated_print_time(eventtime);
    double buffer_time = std::min(2., print_time - est_print_time);
    if (!toolhead_->lookahead_empty())
        // Toolhead is busy
        return eventtime + READY_TIMEOUT + std::max(0., buffer_time);
    if (buffer_time > -READY_TIMEOUT)
        // Wait for ready timeout
        return eventtime + READY_TIMEOUT + buffer_time;
    if (gcode_.in_script_depth())
        // Gcode class busy
        return eventtime + READY_TIMEOUT;
    // Transition to "ready" state (idle_timeout:ready: no listeners yet)
    it.state = "Ready";
    return eventtime + it.timeout;
}

JValue
Printer::idle_timeout_status(double eventtime)
{
    JValue o = JValue::make_dict();
    double printing_time = 0.;
    if (idle_ && idle_->state == "Printing")
        printing_time = eventtime - idle_->last_print_start_systime;
    o.dict->set("state", JValue::str(idle_ ? idle_->state : "Idle"));
    o.dict->set("printing_time", JValue::number(printing_time));
    o.dict->set("idle_timeout", JValue::number(idle_ ? idle_->timeout : 600.));
    return o;
}

} // namespace kl
