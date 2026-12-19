// Arcs: extras/gcode_arcs.py.  With [gcode_arcs], G2/G3 (clockwise /
// counterclockwise, center given by I/J/K) are split into G1 moves of
// about `resolution` mm; G17/G18/G19 select the XY/XZ/YZ plane, the third
// axis moving linearly (helix).
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "klippy/printer.hpp"
#include "printer_internal.hpp"

#include <cmath>
#include <cstdio>

namespace kl {

enum { X_AXIS = 0, Y_AXIS = 1, Z_AXIS = 2 };

bool
Printer::load_gcode_arcs(std::set<std::string> *handled, std::string *err)
{
    (void)err;
    if (!config_.has_section("gcode_arcs"))
        return true;
    ConfigSection sec = config_.getsection("gcode_arcs");
    arc_mm_per_segment_ = sec.getfloat("resolution", 1., NAN, NAN, 0.);
    handled->insert("gcode_arcs");
    gcode_.register_command("G2", [this](GCodeCommand &g, std::string *e) {
        return cmd_arc(g, true, e);
    });
    gcode_.register_command("G3", [this](GCodeCommand &g, std::string *e) {
        return cmd_arc(g, false, e);
    });
    // Planes: 0 = XY (the default, as before planes existed), 1 = XZ, 2 = YZ
    gcode_.register_command("G17", [this](GCodeCommand &, std::string *) {
        arc_plane_ = 0;
        return true;
    });
    gcode_.register_command("G18", [this](GCodeCommand &, std::string *) {
        arc_plane_ = 1;
        return true;
    });
    gcode_.register_command("G19", [this](GCodeCommand &, std::string *) {
        arc_plane_ = 2;
        return true;
    });
    return true;
}

// The G1 parameter of a computed coordinate: Klipper passes the Python
// float itself, so print it with every digit (strtod gives it back)
static std::string
exact(double v)
{
    char buf[40];
    snprintf(buf, sizeof(buf), "%.17g", v);
    return buf;
}

bool
Printer::cmd_arc(GCodeCommand &g, bool clockwise, std::string *err)
{
    // _cmd_inner()
    if (!gm_.absolute_coord) {
        *err = "G2/G3 does not support relative move mode";
        return false;
    }
    double current[4];
    for (int i = 0; i < 4; i++)
        current[i] = gm_.last_position[i] - gm_.base_position[i];
    bool absolute_extrude = gm_.absolute_extrude;

    double target[3];
    const char *names = "XYZ";
    for (int i = 0; i < 3; i++)
        if (!g.get_float(std::string(1, names[i]), &target[i], err,
                         &current[i]))
            return false;
    if (g.has("R")) {
        double r;
        if (!g.get_float("R", &r, err))
            return false;
        *err = "G2/G3 does not support R moves";
        return false;
    }
    // The plane coordinates and the helical axis
    double zero = 0., I, J, K;
    if (!g.get_float("I", &I, err, &zero) || !g.get_float("J", &J, err, &zero))
        return false;
    double planar[2] = {I, J};
    int alpha = X_AXIS, beta = Y_AXIS, helical = Z_AXIS;
    if (arc_plane_ == 1) {
        if (!g.get_float("K", &K, err, &zero))
            return false;
        planar[0] = I;
        planar[1] = K;
        alpha = X_AXIS, beta = Z_AXIS, helical = Y_AXIS;
    } else if (arc_plane_ == 2) {
        if (!g.get_float("K", &K, err, &zero))
            return false;
        planar[0] = J;
        planar[1] = K;
        alpha = Y_AXIS, beta = Z_AXIS, helical = X_AXIS;
    }
    if (!(planar[0] || planar[1])) {
        *err = "G2/G3 requires IJ, IK or JK parameters";
        return false;
    }

    // planArc() (from Marlin's plan_arc())
    // Radius vector from center to current location
    double r_P = -planar[0];
    double r_Q = -planar[1];
    // Determine angular travel
    double center_P = current[alpha] - r_P;
    double center_Q = current[beta] - r_Q;
    double rt_Alpha = target[alpha] - center_P;
    double rt_Beta = target[beta] - center_Q;
    double angular_travel = std::atan2(r_P * rt_Beta - r_Q * rt_Alpha,
                                       r_P * rt_Alpha + r_Q * rt_Beta);
    if (angular_travel < 0.)
        angular_travel += 2. * M_PI;
    if (clockwise)
        angular_travel -= 2. * M_PI;
    if (angular_travel == 0. && current[alpha] == target[alpha]
        && current[beta] == target[beta])
        // Make a circle if the angular rotation is 0 and the target is
        // the current position
        angular_travel = 2. * M_PI;

    // Determine number of segments
    double linear_travel = target[helical] - current[helical];
    double radius = std::hypot(r_P, r_Q);
    double flat_mm = radius * angular_travel;
    double mm_of_travel = linear_travel ? std::hypot(flat_mm, linear_travel)
                                        : std::fabs(flat_mm);
    double segments = std::max(1., std::floor(mm_of_travel
                                              / arc_mm_per_segment_));

    // Generate coordinates
    double theta_per_segment = angular_travel / segments;
    double linear_per_segment = linear_travel / segments;

    bool has_E = g.has("E"), has_F = g.has("F");
    double asE = 0., asF = 0.;
    if (has_E && !g.get_float("E", &asE, err))
        return false;
    if (has_F && !g.get_float("F", &asF, err))
        return false;
    double e_per_move = 0., e_base = 0.;
    if (has_E) {
        if (absolute_extrude)
            e_base = current[3];
        e_per_move = (asE - e_base) / segments;
    }

    for (int i = 1; i <= (int)segments; i++) {
        double dist_helical = i * linear_per_segment;
        double c_theta = i * theta_per_segment;
        double cos_Ti = std::cos(c_theta);
        double sin_Ti = std::sin(c_theta);
        r_P = -planar[0] * cos_Ti + planar[1] * sin_Ti;
        r_Q = -planar[0] * sin_Ti - planar[1] * cos_Ti;

        double c[3];
        c[alpha] = center_P + r_P;
        c[beta] = center_Q + r_Q;
        c[helical] = current[helical] + dist_helical;
        if (i == segments)
            for (int k = 0; k < 3; k++)
                c[k] = target[k];
        // Convert coords into G1 commands
        GCodeCommand::ParamList params = {
            {"X", exact(c[0])}, {"Y", exact(c[1])}, {"Z", exact(c[2])}};
        if (e_per_move) {
            params.emplace_back("E", exact(e_base + e_per_move));
            if (absolute_extrude)
                e_base += e_per_move;
        }
        if (has_F)
            params.emplace_back("F", exact(asF));
        GCodeCommand g1("G1", "G1", std::move(params));
        if (!cmd_G1(g1, err))
            return false;
    }
    return true;
}

} // namespace kl
