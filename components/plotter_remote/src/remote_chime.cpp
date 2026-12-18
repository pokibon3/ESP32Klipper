// The remotes' sounds (see remote_chime.hpp).
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#include "plotter_remote/remote_chime.hpp"

#include <cmath>
#include <string>

namespace rchime {

void
fanfare(const std::function<void(int, int, int)> &beep)
{
    static const int run[][2] = {
        {784, 70},  {0, 15}, {1047, 70}, {0, 15}, {1319, 70}, {0, 15},  // G5 C6 E6
        {1568, 150}, {0, 60},                                          // G6
        {1319, 70}, {0, 15}, {1568, 70}, {0, 15}};                     // E6 G6
    for (const auto &n : run)
        beep(n[0], n[1], 100);
    // C7, fading
    static const int fade[] = {100, 80, 60, 45, 32, 22, 14, 8, 4};
    for (int v : fade)
        beep(2093, 60, v);
}

bool
print_done(const kl::PrinterSnapshot &s)
{
    static std::string last;
    static bool waiting;
    static int still, polls;
    static double pos[3];
    const std::string &state = s.print.state;
    if (last == "printing" && state == "complete") {
        waiting = true;
        still = polls = 0;
    }
    if (state == "printing")
        waiting = false;
    last = state;
    if (!waiting)
        return false;
    double moved = 0.;
    for (int i = 0; i < 3; i++) {
        moved += fabs(s.live_pos[i] - pos[i]);
        pos[i] = s.live_pos[i];
    }
    bool stopped = s.live_velocity < 0.1 && moved < 0.01;
    still = stopped ? still + 1 : 0;
    // Still for 0.75 s (3 polls), or at most 60 s after "complete"
    if (still >= 3 || ++polls > 240) {
        waiting = false;
        return true;
    }
    return false;
}

} // namespace rchime
