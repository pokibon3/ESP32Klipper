// Delayed G-code: extras/delayed_gcode.py.  [delayed_gcode <name>] runs its
// gcode template `initial_duration` seconds after the printer is ready
// (0 = not at start), and UPDATE_DELAYED_GCODE ID=<name> DURATION=<s>
// schedules it again (0 = cancel).  Calling UPDATE_DELAYED_GCODE from the
// template itself makes it repeat.
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "klippy/printer.hpp"
#include "printer_internal.hpp"

#include <cmath>

namespace kl {

bool
Printer::load_delayed_gcode(std::set<std::string> *handled, std::string *err)
{
    for (const auto &sname : config_.sections()) {
        if (sname.compare(0, 14, "delayed_gcode ") != 0)
            continue;
        ConfigSection sec = config_.getsection(sname);
        auto d = std::make_unique<DelayedGcode>();
        d->name = sname.substr(14);
        if (!d->tmpl.parse(sec.get("gcode"), err)) {
            *err = "[" + sname + "] " + *err;
            return false;
        }
        d->duration = sec.getfloat("initial_duration", 0., 0.);
        DelayedGcode *dp = d.get();
        gcode_.register_mux_command(
            "UPDATE_DELAYED_GCODE", "ID", d->name,
            [this, dp](GCodeCommand &g, std::string *e) {
                double duration;
                if (!g.get_float("DURATION", &duration, e, nullptr, 0.))
                    return false;
                dp->duration = duration;
                if (dp->inside_timer) {
                    dp->repeat = duration != 0.;
                } else {
                    double waketime = TimerList::NEVER;
                    if (duration)
                        waketime = monotonic() + duration;
                    timers_.update_timer(dp->timer, waketime);
                }
                return true;
            }, "Update the duration of a delayed_gcode");
        delayed_gcodes_.push_back(std::move(d));
        handled->insert(sname);
    }
    return true;
}

void
Printer::delayed_gcode_ready()
{
    // _handle_ready()
    for (auto &d : delayed_gcodes_) {
        if (d->timer)
            continue;
        DelayedGcode *dp = d.get();
        double waketime = TimerList::NEVER;
        if (dp->duration)
            waketime = monotonic() + dp->duration;
        dp->timer = timers_.register_timer([this, dp](double eventtime) {
            return delayed_gcode_event(*dp, eventtime);
        }, waketime);
    }
}

double
Printer::delayed_gcode_event(DelayedGcode &d, double eventtime)
{
    // Klipper's run_script() takes the G-code mutex, so the script waits
    // for the command running now.  Here timers can run inside a command
    // that waits (M400, G4 ...): try again shortly instead.
    if (gcode_.in_script_depth())
        return eventtime + 0.050;
    d.inside_timer = true;
    std::string err;
    if (!run_template(d.tmpl, "delayed_gcode " + d.name, {}, &err))
        // gcode.py _process_commands(): the error is reported, then
        // delayed_gcode.py logs the exception
        gcode_.respond_error(err);
    double nextwake = TimerList::NEVER;
    if (d.repeat)
        nextwake = eventtime + d.duration;
    d.inside_timer = d.repeat = false;
    return nextwake;
}

} // namespace kl
