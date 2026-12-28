// Firmware retraction with G10/G11: extras/firmware_retraction.py
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "klippy/printer.hpp"
#include "printer_internal.hpp"

namespace kl {

// The limits of upstream are the integer 1: "1" in the message, not "1.0"
static bool
get_speed(GCodeCommand &g, const char *name, double *v, std::string *err)
{
    double def = *v;
    if (g.get_float(name, v, err, &def, 1.))
        return true;
    const std::string tail = "minimum of 1.0";
    if (err->size() > tail.size()
        && err->compare(err->size() - tail.size(), tail.size(), tail) == 0)
        err->resize(err->size() - 2);
    return false;
}

bool
Printer::load_firmware_retraction(std::set<std::string> *handled,
                                  std::string *err)
{
    if (!config_.has_section("firmware_retraction"))
        return true;
    handled->insert("firmware_retraction");
    ConfigSection sec = config_.getsection("firmware_retraction");
    retraction_ = std::make_unique<FirmwareRetraction>();
    FirmwareRetraction *r = retraction_.get();
    r->retract_length = sec.getfloat("retract_length", 0., 0.);
    r->retract_speed = sec.getfloat("retract_speed", 20., 1.);
    r->unretract_extra_length = sec.getfloat("unretract_extra_length", 0., 0.);
    r->unretract_speed = sec.getfloat("unretract_speed", 10., 1.);
    if (config_.has_error()) {
        *err = config_.error();
        return false;
    }
    r->unretract_length = r->retract_length + r->unretract_extra_length;
    gcode_.register_command("SET_RETRACTION", [r](GCodeCommand &g,
                                                  std::string *e) {
        // As upstream, the values before a bad one are kept
        double len = r->retract_length, extra = r->unretract_extra_length;
        if (!g.get_float("RETRACT_LENGTH", &r->retract_length, e, &len, 0.)
            || !get_speed(g, "RETRACT_SPEED", &r->retract_speed, e)
            || !g.get_float("UNRETRACT_EXTRA_LENGTH",
                            &r->unretract_extra_length, e, &extra, 0.)
            || !get_speed(g, "UNRETRACT_SPEED", &r->unretract_speed, e))
            return false;
        r->unretract_length = r->retract_length + r->unretract_extra_length;
        r->is_retracted = false;
        return true;
    }, "Set firmware retraction parameters");
    gcode_.register_command("GET_RETRACTION", [this, r](GCodeCommand &,
                                                        std::string *) {
        gcode_.respond_info(
            fmt("RETRACT_LENGTH=%.5f RETRACT_SPEED=%.5f"
                " UNRETRACT_EXTRA_LENGTH=%.5f UNRETRACT_SPEED=%.5f",
                r->retract_length, r->retract_speed,
                r->unretract_extra_length, r->unretract_speed));
        return true;
    }, "Report firmware retraction parameters");
    auto move_e = [this](const char *sign, double length, double speed,
                         std::string *e) {
        return gcode_.run_script(
            fmt("SAVE_GCODE_STATE NAME=_retract_state\n"
                "G91\n"
                "G1 E%s%.5f F%d\n"
                "RESTORE_GCODE_STATE NAME=_retract_state",
                sign, length, (int)(speed * 60)), e);
    };
    gcode_.register_command("G10", [r, move_e](GCodeCommand &,
                                               std::string *e) {
        if (!r->is_retracted) {
            if (!move_e("-", r->retract_length, r->retract_speed, e))
                return false;
            r->is_retracted = true;
        }
        return true;
    });
    gcode_.register_command("G11", [r, move_e](GCodeCommand &,
                                               std::string *e) {
        if (r->is_retracted) {
            if (!move_e("", r->unretract_length, r->unretract_speed, e))
                return false;
            r->is_retracted = false;
        }
        return true;
    });
    return true;
}

} // namespace kl
