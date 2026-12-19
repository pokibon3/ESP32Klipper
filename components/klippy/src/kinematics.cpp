// Kinematics: move checks and set_position (kinematics/corexy.py,
// kinematics/cartesian.py).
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
 * Kinematics (corexy.py / cartesian.py)
 ****************************************************************/

bool
Printer::check_move(Move &m, std::string *err)
{
    auto move_error = [&](const char *msg) {
        if (err)
            *err = fmt("%s: %.3f %.3f %.3f [%.3f]", msg, m.end_pos[0],
                       m.end_pos[1], m.end_pos[2], 0.);
        return false;
    };
    auto check_endstops = [&]() {
        for (int i = 0; i < 3; i++) {
            if (m.axes_d[i] != 0. && (m.end_pos[i] < limits_[i][0]
                                      || m.end_pos[i] > limits_[i][1])) {
                if (limits_[i][0] > limits_[i][1])
                    return move_error("Must home axis first");
                return move_error("Move out of range");
            }
        }
        return true;
    };
    double xpos = m.end_pos[0], ypos = m.end_pos[1];
    if (xpos < limits_[0][0] || xpos > limits_[0][1] || ypos < limits_[1][0]
        || ypos > limits_[1][1])
        if (!check_endstops())
            return false;
    if (m.axes_d[2] == 0.)
        return true;
    if (!check_endstops())
        return false;
    double z_ratio = m.move_d / std::fabs(m.axes_d[2]);
    m.limit_speed(max_z_velocity_ * z_ratio, max_z_accel_ * z_ratio);
    return true;
}

void
Printer::set_position(const double pos[3], const char *homing_axes)
{
    toolhead_->set_position(pos);
    for (const char *a = homing_axes; *a; a++) {
        int i = *a - 'x';
        if (i >= 0 && i < 3) {
            limits_[i][0] = axes_min_[i];
            limits_[i][1] = axes_max_[i];
        }
    }
    // gcode_move.reset_last_position()
    for (int i = 0; i < 3; i++)
        gm_.last_position[i] = pos[i];
}

} // namespace kl
