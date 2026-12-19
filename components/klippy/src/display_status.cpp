// M73 and M117 display status commands: extras/display_status.py
// (loaded by [display_status]).
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "klippy/printer.hpp"
#include "printer_internal.hpp"

#include <algorithm>
#include <cmath>

namespace kl {

static constexpr double M73_TIMEOUT = 5.;

bool
Printer::load_display_status(std::set<std::string> *handled, std::string *err)
{
    (void)err;
    if (!config_.has_section("display_status"))
        return true;
    handled->insert("display_status");
    display_ = std::make_unique<DisplayStatus>();
    gcode_.register_command("M73", [this](GCodeCommand &g, std::string *e) {
        if (!g.has("P"))
            return true;
        double progress;
        if (!g.get_float("P", &progress, e))
            return false;
        progress = progress / 100.;
        display_->progress = std::min(1., std::max(0., progress));
        display_->expire_progress = monotonic() + M73_TIMEOUT;
        return true;
    });
    gcode_.register_command("M117", [this](GCodeCommand &g, std::string *) {
        std::string msg = g.get_raw_command_parameters();
        display_->has_message = !msg.empty(); // "or None"
        display_->message = msg;
        return true;
    });
    gcode_.register_command("SET_DISPLAY_TEXT", [this](GCodeCommand &g,
                                                       std::string *) {
        const std::string *msg = g.find("MSG");
        display_->has_message = msg != nullptr;
        display_->message = msg ? *msg : "";
        return true;
    }, "Set or clear the display message");
    return true;
}

JValue
Printer::display_status_status(double eventtime)
{
    DisplayStatus &d = *display_;
    if (d.progress >= 0. && eventtime > d.expire_progress) {
        JValue it = idle_timeout_status(eventtime);
        const JValue *st = it.dict->find("state");
        if (!st || st->s != "Printing")
            d.progress = -1.;
    }
    double progress = d.progress;
    if (progress < 0.)
        progress = sd_ ? sdcard_status().progress : 0.;
    JValue o = JValue::make_dict();
    o.dict->set("progress", JValue::number(progress));
    o.dict->set("message", d.has_message ? JValue::str(d.message)
                                         : JValue::none());
    return o;
}

} // namespace kl
