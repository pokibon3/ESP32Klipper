// G-code commands for moves: gcode_move.py, toolhead.py (G4, M400,
// SET_VELOCITY_LIMIT) and force_move.py (SET_KINEMATIC_POSITION).
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "klippy/printer.hpp"
#include "printer_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "klippy_lite/platform.hpp"

namespace kl {

/****************************************************************
 * G-code commands
 ****************************************************************/

void
Printer::register_commands()
{
    using namespace std::placeholders;
    auto reg = [this](const char *name, bool (Printer::*fn)(GCodeCommand &,
                                                            std::string *)) {
        gcode_.register_command(name, std::bind(fn, this, _1, _2));
    };
    reg("G1", &Printer::cmd_G1);
    reg("G0", &Printer::cmd_G1);
    reg("G4", &Printer::cmd_G4);
    reg("G28", &Printer::cmd_G28);
    reg("QUERY_ENDSTOPS", &Printer::cmd_QUERY_ENDSTOPS);
    reg("M119", &Printer::cmd_QUERY_ENDSTOPS);
    reg("G92", &Printer::cmd_G92);
    reg("M114", &Printer::cmd_M114);
    reg("M220", &Printer::cmd_M220);
    reg("SET_GCODE_OFFSET", &Printer::cmd_SET_GCODE_OFFSET);
    reg("SET_VELOCITY_LIMIT", &Printer::cmd_SET_VELOCITY_LIMIT);
    reg("GET_POSITION", &Printer::cmd_GET_POSITION);
    gcode_.register_command("M221", [this](GCodeCommand &g, std::string *e) {
        // cmd_M221(): Set extrude factor override percentage
        double def = 100., v;
        if (!g.get_float("S", &v, e, &def, NAN, NAN, 0.))
            return false;
        double new_extrude_factor = v / 100.;
        double last_e_pos = gm_.last_position[3];
        double e_value = (last_e_pos - gm_.base_position[3])
                         / gm_.extrude_factor;
        gm_.base_position[3] = last_e_pos - e_value * new_extrude_factor;
        gm_.extrude_factor = new_extrude_factor;
        return true;
    });
    gcode_.register_command("G90", [this](GCodeCommand &, std::string *) {
        gm_.absolute_coord = true;
        return true;
    });
    gcode_.register_command("G91", [this](GCodeCommand &, std::string *) {
        gm_.absolute_coord = false;
        return true;
    });
    gcode_.register_command("M82", [this](GCodeCommand &, std::string *) {
        gm_.absolute_extrude = true;
        return true;
    });
    gcode_.register_command("M83", [this](GCodeCommand &, std::string *) {
        gm_.absolute_extrude = false;
        return true;
    });
    gcode_.register_command("G20", [](GCodeCommand &, std::string *err) {
        *err = "Machine does not support G20 (inches) command";
        return false;
    });
    gcode_.register_command("G21", [](GCodeCommand &, std::string *) {
        return true;
    });
    gcode_.register_command("M400", [this](GCodeCommand &, std::string *) {
        wait_moves();
        return true;
    });
    auto m18 = [this](GCodeCommand &, std::string *err) {
        motor_off(err);
        return true;
    };
    gcode_.register_command("M18", m18);
    gcode_.register_command("M84", m18);
    gcode_.register_command("M204", [this](GCodeCommand &g, std::string *err) {
        double accel;
        if (g.has("S")) {
            if (!g.get_float("S", &accel, err, nullptr, NAN, NAN, 0.))
                return false;
        } else if (g.has("P") && g.has("T")) {
            double p, t;
            if (!g.get_float("P", &p, err, nullptr, NAN, NAN, 0.)
                || !g.get_float("T", &t, err, nullptr, NAN, NAN, 0.))
                return false;
            accel = std::min(p, t);
        } else {
            return true;
        }
        toolhead_->max_accel = accel;
        toolhead_->update_limits();
        return true;
    });
    gcode_.register_command("M112", [this](GCodeCommand &, std::string *) {
        mcu_.emergency_stop();
        return true;
    });
    // HELP texts as in Klipper (gcode_move.py, toolhead.py,
    // query_endstops.py)
    gcode_.set_help("SET_GCODE_OFFSET",
                    "Set a virtual offset to g-code positions");
    gcode_.set_help("GET_POSITION",
                    "Return information on the current location of the "
                    "toolhead");
    gcode_.set_help("QUERY_ENDSTOPS", "Report on the status of each endstop");
    gcode_.set_help("SET_VELOCITY_LIMIT", "Set printer velocity limits");
}

bool
Printer::cmd_G1(GCodeCommand &g, std::string *err)
{
    // gcode_move.py cmd_G1()
    if (!is_ready()) {
        *err = state_message();
        return false;
    }
    if (!tmc_prepare(err))
        return false;
    const char *axes = "XYZE";
    for (int pos = 0; pos < 4; pos++) {
        std::string a(1, axes[pos]);
        if (!g.has(a))
            continue;
        double v;
        if (!g.get_float(a, &v, err)) {
            *err = "Unable to parse move '" + g.get_commandline() + "'";
            return false;
        }
        bool absolute_coord = gm_.absolute_coord;
        if (pos == 3) {
            v *= gm_.extrude_factor;
            if (!gm_.absolute_extrude)
                absolute_coord = false;
        }
        if (!absolute_coord)
            // value relative to position of last move
            gm_.last_position[pos] += v;
        else
            // value relative to base coordinate position
            gm_.last_position[pos] = v + gm_.base_position[pos];
    }
    if (g.has("F")) {
        double f;
        if (!g.get_float("F", &f, err))
            return false;
        if (f <= 0.) {
            *err = "Invalid speed in '" + g.get_commandline() + "'";
            return false;
        }
        gm_.speed = f * gm_.speed_factor;
    }
    double t0 = monotonic();
    bool moved = move_with_transform(gm_.last_position, gm_.speed, err);
    last_move_submit_ = monotonic();
    stats_.move_s += last_move_submit_ - t0;
    if (!moved)
        return false;
    throttle();
    return true;
}

bool
Printer::cmd_G4(GCodeCommand &g, std::string *err)
{
    double def = 0., p;
    if (!g.get_float("P", &p, err, &def, 0.))
        return false;
    toolhead_->dwell(p / 1000.);
    throttle();
    return true;
}

bool
Printer::cmd_G92(GCodeCommand &g, std::string *err)
{
    const char *axes = "XYZE";
    bool any = false;
    for (int pos = 0; pos < 4; pos++) {
        std::string a(1, axes[pos]);
        if (!g.has(a))
            continue;
        double offset;
        if (!g.get_float(a, &offset, err))
            return false;
        if (pos == 3)
            offset *= gm_.extrude_factor;
        gm_.base_position[pos] = gm_.last_position[pos] - offset;
        any = true;
    }
    if (!any)
        for (int pos = 0; pos < 4; pos++)
            gm_.base_position[pos] = gm_.last_position[pos];
    return true;
}

void
Printer::gcode_position(double p[4]) const
{
    // gcode_move.py _get_gcode_position()
    for (int i = 0; i < 4; i++)
        p[i] = gm_.last_position[i] - gm_.base_position[i];
    p[3] /= gm_.extrude_factor;
}

bool
Printer::cmd_SET_GCODE_OFFSET(GCodeCommand &g, std::string *err)
{
    double move_delta[4] = {0., 0., 0., 0.};
    const char *axes = "XYZE";
    for (int pos = 0; pos < 4; pos++) {
        std::string axis(1, axes[pos]);
        double offset;
        if (g.has(axis)) {
            if (!g.get_float(axis, &offset, err))
                return false;
        } else if (g.has(axis + "_ADJUST")) {
            if (!g.get_float(axis + "_ADJUST", &offset, err))
                return false;
            offset += gm_.homing_position[pos];
        } else {
            continue;
        }
        double delta = offset - gm_.homing_position[pos];
        move_delta[pos] = delta;
        gm_.base_position[pos] += delta;
        gm_.homing_position[pos] = offset;
    }
    // Move the toolhead the given offset if requested
    int64_t zero = 0, move;
    if (!g.get_int("MOVE", &move, err, &zero))
        return false;
    if (move) {
        double speed;
        if (!g.get_float("MOVE_SPEED", &speed, err, &gm_.speed, NAN, NAN, 0.)
            || !tmc_prepare(err))
            return false;
        for (int pos = 0; pos < 4; pos++)
            gm_.last_position[pos] += move_delta[pos];
        if (!move_with_transform(gm_.last_position, speed, err))
            return false;
        throttle();
    }
    return true;
}

bool
Printer::cmd_M114(GCodeCommand &, std::string *)
{
    double p[4];
    gcode_position(p);
    gcode_.respond_raw(fmt("X:%.3f Y:%.3f Z:%.3f E:%.3f", p[0], p[1], p[2],
                           p[3]));
    return true;
}

bool
Printer::cmd_M220(GCodeCommand &g, std::string *err)
{
    double def = 100., v;
    if (!g.get_float("S", &v, err, &def, NAN, NAN, 0.))
        return false;
    v /= 60. * 100.;
    gm_.speed = gm_.speed / gm_.speed_factor * v;
    gm_.speed_factor = v;
    return true;
}

bool
Printer::cmd_SET_VELOCITY_LIMIT(GCodeCommand &g, std::string *err)
{
    ToolHead &th = *toolhead_;
    double v;
    if (g.has("VELOCITY")) {
        if (!g.get_float("VELOCITY", &v, err, nullptr, NAN, NAN, 0.))
            return false;
        th.max_velocity = v;
    }
    if (g.has("ACCEL")) {
        if (!g.get_float("ACCEL", &v, err, nullptr, NAN, NAN, 0.))
            return false;
        th.max_accel = v;
    }
    if (g.has("SQUARE_CORNER_VELOCITY")) {
        if (!g.get_float("SQUARE_CORNER_VELOCITY", &v, err, nullptr, 0.))
            return false;
        th.square_corner_velocity = v;
    }
    if (g.has("MINIMUM_CRUISE_RATIO")) {
        if (!g.get_float("MINIMUM_CRUISE_RATIO", &v, err, nullptr, 0., NAN,
                         NAN, 1.))
            return false;
        th.min_cruise_ratio = v;
    }
    th.update_limits();
    gcode_.respond_info(fmt("max_velocity: %.6f\nmax_accel: %.6f\n"
                            "minimum_cruise_ratio: %.6f\n"
                            "square_corner_velocity: %.6f",
                            th.max_velocity, th.max_accel, th.min_cruise_ratio,
                            th.square_corner_velocity));
    return true;
}

bool
Printer::cmd_SET_KINEMATIC_POSITION(GCodeCommand &g, std::string *err)
{
    // force_move.py
    toolhead_->get_last_move_time();
    const double *cur = toolhead_->commanded_pos();
    double pos[3];
    const char *axes = "XYZ";
    for (int i = 0; i < 3; i++)
        if (!g.get_float(std::string(1, axes[i]), &pos[i], err, &cur[i]))
            return false;
    std::string homed;
    if (!g.get("SET_HOMED", &homed, err, "xyz"))
        return false;
    for (auto &c : homed)
        c = (char)tolower((unsigned char)c);
    std::string clear;
    // "CLEAR" is an alias for "CLEAR_HOMED"
    if (!g.get(g.has("CLEAR_HOMED") ? "CLEAR_HOMED" : "CLEAR", &clear, err,
               ""))
        return false;
    set_position(pos, homed.c_str());
    for (char c : clear) {
        int i = tolower((unsigned char)c) - 'x';
        if (i >= 0 && i < 3) {
            limits_[i][0] = 1.;
            limits_[i][1] = -1.;
        }
    }
    return true;
}

bool
Printer::cmd_GET_POSITION(GCodeCommand &, std::string *)
{
    std::string mcu_pos = "mcu:", stepper_pos = "stepper:";
    double spos[3] = {0., 0., 0.}, kin[3];
    int n = 0;
    for (PrinterStepper *s : kin_steppers()) {
        spos[n] = itersolve_get_commanded_pos(s->active_sk());
        mcu_pos += fmt(" %s:%lld", s->name.c_str(),
                       (long long)s->get_mcu_position());
        stepper_pos += fmt(" %s:%.6f", s->name.c_str(), spos[n++]);
    }
    calc_position(spos, kin);
    auto xyze = [](const char *name, const double *p, int count) {
        std::string s = std::string("\n") + name;
        for (int i = 0; i < count; i++)
            s += fmt(" %c:%.6f", "XYZE"[i], p[i]);
        return s;
    };
    gcode_.respond_info(mcu_pos + "\n" + stepper_pos
                        + xyze("kinematic:", kin, 3)
                        + xyze("toolhead:", toolhead_->commanded_pos(), 4)
                        + xyze("gcode:", gm_.last_position, 4)
                        + xyze("gcode base:", gm_.base_position, 4)
                        + xyze("gcode homing:", gm_.homing_position, 3));
    return true;
}

} // namespace kl
