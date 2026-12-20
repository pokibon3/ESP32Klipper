// Extruder motion: kinematics/extruder.py ([extruder] PrinterExtruder and
// ExtruderStepper).  The extruder is the toolhead's extra axis E: its own
// trapq, the move checks (max_extrude_cross_section, extrude-only limits),
// the junction limit (instantaneous_corner_velocity), and pressure advance
// in kin_extruder.c (built unmodified).
//
// The hotend heater (heater_pin, sensor_*, control, min_extrude_temp,
// M104/M109) is set up in heaters.cpp (extruder_setup_heater()).  Not
// ported yet: more than one extruder ([extruder1], [extruder_stepper]).
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "klippy/printer.hpp"
#include "printer_internal.hpp"

#include <algorithm>
#include <cmath>

namespace kl {

/****************************************************************
 * PrinterExtruder (ExtraAxis of the toolhead)
 ****************************************************************/

bool
Printer::Extruder::check_move(Move &move, int ea_index, std::string *err)
{
    bool can_extrude;
    {
        std::lock_guard<std::mutex> g(heater->lock);
        can_extrude = heater->can_extrude;
    }
    if (!can_extrude) {
        if (err)
            *err = "Extrude below minimum temp\n"
                   "See the 'min_extrude_temp' config option for details";
        return false;
    }
    double axis_r = move.axes_r[ea_index];
    double axis_d = move.axes_d[ea_index];
    if ((!move.axes_d[0] && !move.axes_d[1]) || axis_r < 0.) {
        // Extrude only move (or retraction move) - limit accel and velocity
        if (std::fabs(axis_d) > max_e_dist) {
            if (err)
                *err = fmt("Extrude only move too long (%.3fmm vs %.3fmm)\n"
                           "See the 'max_extrude_only_distance' config"
                           " option for details", axis_d, max_e_dist);
            return false;
        }
        double inv_extrude_r = 1. / std::fabs(axis_r);
        move.limit_speed(max_e_velocity * inv_extrude_r,
                         max_e_accel * inv_extrude_r);
    } else if (axis_r > max_extrude_ratio) {
        if (axis_d <= nozzle_diameter * max_extrude_ratio)
            // Permit extrusion if amount extruded is tiny
            return true;
        double area = axis_r * filament_area;
        if (err)
            *err = fmt("Move exceeds maximum extrusion (%.3fmm^2 vs %.3fmm^2)"
                       "\nSee the 'max_extrude_cross_section' config option"
                       " for details", area, max_extrude_ratio * filament_area);
        return false;
    }
    return true;
}

double
Printer::Extruder::calc_junction(const Move &prev_move, const Move &move,
                                 int ea_index)
{
    double diff_r = move.axes_r[ea_index] - prev_move.axes_r[ea_index];
    if (diff_r) {
        double v = instant_corner_v / std::fabs(diff_r);
        return v * v;
    }
    return move.max_cruise_v2;
}

void
Printer::Extruder::process_move(double print_time, const Move &move,
                                int ea_index)
{
    double axis_r = move.axes_r[ea_index];
    double accel = move.accel * axis_r;
    double start_v = move.start_v * axis_r;
    double cruise_v = move.cruise_v * axis_r;
    double can_pressure_advance = 0.;
    if (axis_r > 0. && (move.axes_d[0] || move.axes_d[1]))
        can_pressure_advance = 1.;
    // Queue movement (x is extruder movement, y is pressure advance flag)
    trapq_append(tq, print_time, move.accel_t, move.cruise_t, move.decel_t,
                 move.start_pos[ea_index], 0., 0.,
                 1., can_pressure_advance, 0.,
                 start_v, cruise_v, accel);
    last_position = move.end_pos[ea_index];
}

/****************************************************************
 * Config ([extruder])
 ****************************************************************/

bool
Printer::load_extruder(std::set<std::string> *handled, std::string *err)
{
    // extruder.py add_printer_objects(): [extruder] (extruder1.. are not
    // supported yet and stay "not supported" warnings)
    if (!config_.has_section("extruder"))
        return true;
    ConfigSection sec = config_.getsection("extruder");
    auto e = std::make_unique<Extruder>();
    // PrinterExtruder.__init__() (the heater: extruder_setup_heater(),
    // after the other sections, as Klipper builds the toolhead last)
    e->nozzle_diameter = sec.getfloat("nozzle_diameter", 0., NAN, NAN, 0.);
    if (!sec.has("nozzle_diameter"))
        sec.get("nozzle_diameter");
    double filament_diameter = sec.getfloat("filament_diameter", 0.,
                                            e->nozzle_diameter);
    if (!sec.has("filament_diameter"))
        sec.get("filament_diameter");
    if (config_.has_error()) {
        *err = config_.error();
        return false;
    }
    e->filament_area = M_PI * (filament_diameter * .5)
                       * (filament_diameter * .5);
    double def_max_cross_section = 4. * e->nozzle_diameter
                                   * e->nozzle_diameter;
    double def_max_extrude_ratio = def_max_cross_section / e->filament_area;
    double max_cross_section = sec.getfloat("max_extrude_cross_section",
                                            def_max_cross_section, NAN, NAN,
                                            0.);
    e->max_extrude_ratio = max_cross_section / e->filament_area;
    e->max_e_velocity = sec.getfloat(
        "max_extrude_only_velocity",
        toolhead_->max_velocity * def_max_extrude_ratio, NAN, NAN, 0.);
    e->max_e_accel = sec.getfloat(
        "max_extrude_only_accel",
        toolhead_->max_accel * def_max_extrude_ratio, NAN, NAN, 0.);
    e->max_e_dist = sec.getfloat("max_extrude_only_distance", 50., 0.);
    e->instant_corner_v = sec.getfloat("instantaneous_corner_velocity", 1.,
                                       0.);
    // Setup extruder trapq (trapezoidal motion queue)
    e->tq = mq_->allocate_trapq();
    // Setup extruder stepper
    if (sec.has("step_pin") || sec.has("dir_pin")
        || sec.has("rotation_distance")) {
        // ExtruderStepper.__init__()
        e->config_pa = sec.getfloat("pressure_advance", 0., 0.);
        e->config_smooth_time = sec.getfloat("pressure_advance_smooth_time",
                                             0.040, NAN, .200, 0.);
        if (!load_stepper(sec, 0, err, false))
            return false;
        PrinterStepper *s = steppers_.back().get();
        s->kin_sk = extruder_stepper_alloc();
        itersolve_set_trapq(s->kin_sk, e->tq, s->step_dist);
        s->motion_trapq = e->tq;
        syncemitter_set_stepper_kinematics(s->se, s->kin_sk);
        mq_->add_stepper_kinematics(s->kin_sk);
        e->stepper = s;
        e->motion_queue = "extruder";
    }
    if (config_.has_error()) {
        *err = config_.error();
        return false;
    }
    extruder_ = std::move(e);
    toolhead_->set_extruder(extruder_.get(), 0.);
    handled->insert("extruder");
    register_extruder_commands();
    return true;
}

/****************************************************************
 * ExtruderStepper
 ****************************************************************/

void
Printer::extruder_connect()
{
    // ExtruderStepper._handle_connect()
    if (extruder_ && extruder_->stepper)
        set_pressure_advance(extruder_->config_pa,
                             extruder_->config_smooth_time);
}

void
Printer::set_pressure_advance(double pressure_advance, double smooth_time)
{
    // ExtruderStepper._set_pressure_advance()
    Extruder &e = *extruder_;
    double old_smooth_time = e.pressure_advance_smooth_time;
    if (!e.pressure_advance)
        old_smooth_time = 0.;
    double new_smooth_time = smooth_time;
    if (!pressure_advance)
        new_smooth_time = 0.;
    stepper_kinematics *sk = e.stepper->kin_sk;
    if (new_smooth_time != old_smooth_time) {
        // Need full kinematic flush to change the smooth time
        toolhead_->flush_step_generation();
        extruder_set_pressure_advance(sk, 0., pressure_advance,
                                      new_smooth_time);
        mq_->check_step_generation_scan_windows();
    } else {
        toolhead_->register_lookahead_callback(
            [sk, pressure_advance, new_smooth_time](double print_time) {
                extruder_set_pressure_advance(sk, print_time,
                                              pressure_advance,
                                              new_smooth_time);
            });
    }
    e.pressure_advance = pressure_advance;
    e.pressure_advance_smooth_time = smooth_time;
}

void
Printer::register_extruder_commands()
{
    Extruder *e = extruder_.get();
    auto set_pa = [this, e](GCodeCommand &g, std::string *err) {
        // ExtruderStepper.cmd_SET_PRESSURE_ADVANCE()
        double pa, st;
        if (!g.get_float("ADVANCE", &pa, err, &e->pressure_advance, 0.)
            || !g.get_float("SMOOTH_TIME", &st, err,
                            &e->pressure_advance_smooth_time, 0., .200))
            return false;
        set_pressure_advance(pa, st);
        gcode_.respond_info(fmt("pressure_advance: %.6f\n"
                                "pressure_advance_smooth_time: %.6f", pa, st));
        return true;
    };
    const char *pa_help = "Set pressure advance parameters";
    if (e->stepper) {
        // cmd_default_SET_PRESSURE_ADVANCE(): the active extruder (the
        // only one) when EXTRUDER is not given
        gcode_.register_mux_default(
            "SET_PRESSURE_ADVANCE", "EXTRUDER",
            [e, set_pa](GCodeCommand &g, std::string *err) {
                if (!e->stepper->motion_trapq
                    || e->stepper->motion_trapq != e->tq) {
                    *err = "Unable to infer active extruder stepper";
                    return false;
                }
                return set_pa(g, err);
            }, pa_help);
        gcode_.register_mux_command("SET_PRESSURE_ADVANCE", "EXTRUDER",
                                    "extruder", set_pa, pa_help);
        gcode_.register_mux_command(
            "SET_EXTRUDER_ROTATION_DISTANCE", "EXTRUDER", "extruder",
            [this, e](GCodeCommand &g, std::string *err) {
                return cmd_SET_E_ROTATION_DISTANCE(*e->stepper, g, err);
            }, "Set extruder rotation distance");
        gcode_.register_mux_command(
            "SYNC_EXTRUDER_MOTION", "EXTRUDER", "extruder",
            [this, e](GCodeCommand &g, std::string *err) {
                // ExtruderStepper.cmd_SYNC_EXTRUDER_MOTION()
                std::string ename;
                if (!g.get("MOTION_QUEUE", &ename, err))
                    return false;
                // sync_to_extruder()
                toolhead_->flush_step_generation();
                PrinterStepper &s = *e->stepper;
                if (ename.empty()) {
                    itersolve_set_trapq(s.kin_sk, nullptr, s.step_dist);
                    s.motion_trapq = nullptr;
                    e->motion_queue.clear();
                } else {
                    if (ename != "extruder") {
                        *err = "'" + ename + "' is not a valid extruder.";
                        return false;
                    }
                    // stepper.set_position([extruder.last_position, 0, 0])
                    int64_t mcu_pos = s.get_mcu_position();
                    itersolve_set_position(s.kin_sk, e->last_position, 0.,
                                           0.);
                    s.mcu_position_offset = mcu_pos * s.step_dist
                        - itersolve_get_commanded_pos(s.kin_sk);
                    itersolve_set_trapq(s.kin_sk, e->tq, s.step_dist);
                    s.motion_trapq = e->tq;
                    e->motion_queue = ename;
                }
                mq_->check_step_generation_scan_windows();
                gcode_.respond_info("Extruder 'extruder' now syncing with '"
                                    + ename + "'");
                return true;
            }, "Set extruder stepper motion queue");
    }
    gcode_.register_mux_command(
        "ACTIVATE_EXTRUDER", "EXTRUDER", "extruder",
        [this](GCodeCommand &, std::string *) {
            // The only extruder is always the active one
            gcode_.respond_info("Extruder extruder already active");
            return true;
        }, "Change the active extruder");
}

bool
Printer::cmd_SET_E_ROTATION_DISTANCE(PrinterStepper &s, GCodeCommand &g,
                                     std::string *err)
{
    // ExtruderStepper.cmd_SET_E_ROTATION_DISTANCE()
    double rotation_dist;
    if (g.has("DISTANCE")) {
        if (!g.get_float("DISTANCE", &rotation_dist, err))
            return false;
        if (!rotation_dist) {
            *err = "Rotation distance can not be zero";
            return false;
        }
        bool next_invert_dir = s.orig_invert_dir;
        if (rotation_dist < 0.) {
            next_invert_dir = !s.orig_invert_dir;
            rotation_dist = -rotation_dist;
        }
        toolhead_->flush_step_generation();
        // MCU_stepper.set_rotation_distance()
        int64_t mcu_pos = s.get_mcu_position();
        s.rotation_distance = rotation_dist;
        s.step_dist = rotation_dist / s.steps_per_rotation;
        itersolve_set_trapq(s.kin_sk, s.motion_trapq, s.step_dist);
        s.mcu_position_offset = mcu_pos * s.step_dist
            - itersolve_get_commanded_pos(s.kin_sk);
        // MCU_stepper.set_dir_inverted()
        if (next_invert_dir != s.invert_dir) {
            s.invert_dir = next_invert_dir;
            stepcompress_set_invert_sdir(s.sc, next_invert_dir);
        }
    } else {
        rotation_dist = s.rotation_distance;
    }
    if (s.invert_dir != s.orig_invert_dir)
        rotation_dist = -rotation_dist;
    gcode_.respond_info(fmt("Extruder 'extruder' rotation distance set to"
                            " %0.6f", rotation_dist));
    return true;
}

/****************************************************************
 * Hotend heater
 ****************************************************************/

bool
Printer::extruder_setup_heater(std::string *err)
{
    // PrinterExtruder.__init__(): pheaters.setup_heater(config, 'T0'), and
    // M104/M109 for [extruder]
    if (!extruder_)
        return true;
    Heater *h = setup_heater(config_.getsection("extruder"), "T0", err);
    if (!h)
        return false;
    extruder_->heater = h;
    auto set = [this](GCodeCommand &g, std::string *e, bool wait) {
        // cmd_M104(): Set Extruder Temperature (and wait: M109)
        double zero = 0., temp;
        if (!g.get_float("S", &temp, e, &zero))
            return false;
        if (g.has("T")) {
            int64_t index;
            if (!g.get_int("T", &index, e))
                return false;
            if (index < 0) {
                *e = "Error on '" + g.get_commandline()
                     + "': T must have minimum of 0";
                return false;
            }
            if (index) {
                // extruder<n>: not supported, as not configured
                if (temp <= 0.)
                    return true;
                *e = "Extruder not configured";
                return false;
            }
        }
        return set_temperature(*extruder_->heater, temp, wait, e);
    };
    gcode_.register_command("M104", [set](GCodeCommand &g, std::string *e) {
        return set(g, e, false);
    });
    gcode_.register_command("M109", [set](GCodeCommand &g, std::string *e) {
        return set(g, e, true);
    });
    return true;
}

} // namespace kl
