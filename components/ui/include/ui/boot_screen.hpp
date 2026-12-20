// Start-up screen: shown as soon as the display runs, over the printer's
// screen until Klippy is ready, while the start goes on in klippy_task.
// A splash: the "Pochitron2" logo (the business card's title,
// splash_logo.c from tools/make_splash_logo.py), ESP32Klipper's version
// (git describe) and the step in progress.  When a step fails, or the
// WiFi reset button is held, it shows the list of the steps (storage,
// microSD, WiFi, printer.cfg, MCU, Klippy) with their state instead, and
// stays (tap or press to close).
//
// step() / finish() / post() may be called from any task; the rest only
// from the LVGL task.
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#pragma once

#include <functional>
#include <string>

namespace kl {
namespace boot {

enum State { PENDING, OK, WARN, FAIL };

// Set (or add) the line of a step: "name  text"
void step(const std::string &name, const std::string &text,
          State st = PENDING);
// The start is over: the screen closes (after a moment), or with
// keep = true stays until tapped (something failed)
void finish(bool keep);
// Run fn in the LVGL task (e.g. build the printer's screen)
void post(std::function<void()> fn);

// LVGL task: build the screen (on the top layer) and its timer
void create();
bool visible();
// Finished and still shown (a tap or press closes it)
bool closable();
void close();
// Button held since the start (AtomS3R): WiFi reset bar, 0..1, < 0 gone
void reset_holding(float fraction);

} // namespace boot
} // namespace kl
