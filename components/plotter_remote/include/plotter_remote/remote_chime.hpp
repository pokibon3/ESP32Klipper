// The remotes' sounds, the same on every board: the tune at the end of a
// print and when to play it.  The board plays the notes (cyd::beep,
// jc3248::beep).
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#pragma once

#include <functional>

#include "klippy/printer.hpp"

namespace rchime {

// A short fanfare: a rising arpeggio, a bounce and a held top note that
// fades out (played in steps of falling volume).  beep(hz, ms, volume %),
// hz 0 = rest.
void fanfare(const std::function<void(int hz, int ms, int volume)> &beep);

// Call every 250 ms with the newest snapshot: true once, when a print has
// gone from "printing" to "complete" and the head has stopped ("complete"
// comes when the file's last line is read, while the moves queued ahead
// are still running)
bool print_done(const kl::PrinterSnapshot &s);

} // namespace rchime
