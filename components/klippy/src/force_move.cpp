// Moving one stepper by itself: extras/force_move.py.  STEPPER_BUZZ for
// every stepper; FORCE_MOVE and SET_KINEMATIC_POSITION only with
// [force_move] enable_force_move: True.  Also SET_STEPPER_ENABLE
// (stepper_enable.py), registered here per stepper.
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "klippy/printer.hpp"
#include "printer_internal.hpp"

#include <cmath>

namespace kl {

static constexpr double BUZZ_DISTANCE = 1.;
static constexpr double BUZZ_VELOCITY = BUZZ_DISTANCE / .250;

// Calculate a move's accel_t, cruise_t, and cruise_v
static void
calc_move_time(double dist, double speed, double accel, double *axis_r,
               double *accel_t, double *cruise_t, double *cruise_v)
{
    *axis_r = 1.;
    if (dist < 0.) {
        *axis_r = -1.;
        dist = -dist;
    }
    if (!accel || !dist) {
        *accel_t = 0.;
        *cruise_t = dist / speed;
        *cruise_v = speed;
        return;
    }
    double max_cruise_v2 = dist * accel;
    if (max_cruise_v2 < speed * speed)
        speed = std::sqrt(max_cruise_v2);
    *accel_t = speed / accel;
    double accel_decel_d = *accel_t * speed;
    *cruise_t = (dist - accel_decel_d) / speed;
    *cruise_v = speed;
}

bool
Printer::load_force_move(std::set<std::string> *handled, std::string *err)
{
    (void)err;
    if (config_.has_section("force_move")) {
        ConfigSection sec = config_.getsection("force_move");
        enable_force_move_ = sec.getboolean("enable_force_move", false);
        handled->insert("force_move");
    }
    // Setup iterative solver
    force_trapq_ = mq_->allocate_trapq();
    force_sk_ = cartesian_stepper_alloc('x');
    if (enable_force_move_)
        gcode_.register_command(
            "SET_KINEMATIC_POSITION",
            [this](GCodeCommand &g, std::string *e) {
                return cmd_SET_KINEMATIC_POSITION(g, e);
            }, "Force a low-level kinematic position");
    for (auto &st : steppers_) {
        PrinterStepper *s = st.get();
        // stepper_enable.py register_stepper()
        gcode_.register_mux_command(
            "SET_STEPPER_ENABLE", "STEPPER", s->name,
            [this, s](GCodeCommand &g, std::string *e) {
                int64_t one = 1, enable;
                if (!g.get_int("ENABLE", &enable, e, &one))
                    return false;
                if (enable && !tmc_prepare(e))
                    return false;
                set_motors_enable({s}, enable != 0);
                return true;
            }, "Enable/disable individual stepper by name");
        // force_move.py register_stepper()
        gcode_.register_mux_command(
            "STEPPER_BUZZ", "STEPPER", s->name,
            [this, s](GCodeCommand &, std::string *e) {
                if (!tmc_prepare(e))
                    return false;
                bool did_enable = set_motors_enable({s}, true);
                for (int i = 0; i < 10; i++) {
                    manual_move(*s, BUZZ_DISTANCE, BUZZ_VELOCITY, 0.);
                    toolhead_->dwell(.050);
                    manual_move(*s, -BUZZ_DISTANCE, BUZZ_VELOCITY, 0.);
                    toolhead_->dwell(.450);
                }
                if (did_enable)
                    set_motors_enable({s}, false);
                return true;
            }, "Oscillate a given stepper to help id it");
        if (enable_force_move_)
            gcode_.register_mux_command(
                "FORCE_MOVE", "STEPPER", s->name,
                [this, s](GCodeCommand &g, std::string *e) {
                    double distance, speed, accel, zero = 0.;
                    if (!g.get_float("DISTANCE", &distance, e)
                        || !g.get_float("VELOCITY", &speed, e, nullptr, NAN,
                                        NAN, 0.)
                        || !g.get_float("ACCEL", &accel, e, &zero, 0.))
                        return false;
                    if (!tmc_prepare(e))
                        return false;
                    set_motors_enable({s}, true);
                    manual_move(*s, distance, speed, accel);
                    return true;
                }, "Manually move a stepper; invalidates kinematics");
    }
    return true;
}

void
Printer::manual_move(PrinterStepper &s, double dist, double speed,
                     double accel)
{
    // ForceMove.manual_move()
    toolhead_->flush_step_generation();
    // stepper.set_stepper_kinematics(self.stepper_kinematics), set_trapq()
    auto set_mcu_position = [&s](int64_t mcu_pos) {
        s.mcu_position_offset = mcu_pos * s.step_dist
            - itersolve_get_commanded_pos(s.active_sk());
    };
    int64_t mcu_pos = s.get_mcu_position();
    s.force_sk = force_sk_;
    syncemitter_set_stepper_kinematics(s.se, force_sk_);
    itersolve_set_trapq(force_sk_, force_trapq_, s.step_dist);
    set_mcu_position(mcu_pos);
    // stepper.set_position((0., 0., 0.))
    mcu_pos = s.get_mcu_position();
    itersolve_set_position(force_sk_, 0., 0., 0.);
    set_mcu_position(mcu_pos);

    double axis_r, accel_t, cruise_t, cruise_v;
    calc_move_time(dist, speed, accel, &axis_r, &accel_t, &cruise_t,
                   &cruise_v);
    double print_time = toolhead_->get_last_move_time();
    trapq_append(force_trapq_, print_time, accel_t, cruise_t, accel_t,
                 0., 0., 0., axis_r, 0., 0., 0., cruise_v, accel);
    print_time = print_time + accel_t + cruise_t + accel_t;
    mq_->note_mcu_movequeue_activity(print_time);
    toolhead_->dwell(accel_t + cruise_t + accel_t);
    toolhead_->flush_step_generation();

    // stepper.set_trapq(prev_trapq), set_stepper_kinematics(prev_sk)
    itersolve_set_trapq(force_sk_, nullptr, s.step_dist);
    mcu_pos = s.get_mcu_position();
    s.force_sk = nullptr;
    syncemitter_set_stepper_kinematics(s.se, s.active_sk());
    itersolve_set_trapq(s.active_sk(), toolhead_->get_trapq(), s.step_dist);
    set_mcu_position(mcu_pos);
    mq_->wipe_trapq(force_trapq_);
}

} // namespace kl
