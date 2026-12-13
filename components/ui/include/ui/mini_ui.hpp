// Status screen for small displays with one button (M5Stack AtomS3R,
// 128x128).  The printer is run from Mainsail; the screen shows the state,
// the network address (or the setup access point and its password), the
// job and the position, and the button does what a plotter needs at hand:
//
//   printing:  press = pause, hold = cancel
//   paused:    press = resume, hold = cancel
//   idle:      hold = print the button file (PLOTTER_BUTTON_FILE),
//              press = show the status for a while
//   shutdown:  hold = restart (FIRMWARE_RESTART)
//   held while the board starts (5 s): reset the WiFi settings
//
// While the setup access point is open (no network joined) the screen
// shows the QR code for the phone (press: the status for a while).
//
// While idle the screen shows a face in the style of Stack-chan
// (m5stack-avatar: two round eyes and a mouth) that blinks; the mouth
// opens while the button is held.
//
// Same rules as PlotterUi: every call from the LVGL task.
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#pragma once

#include <cstdint>
#include <string>

#include "ui/plotter_ui.hpp"

namespace kl {

class MiniUi {
public:
    // button_file: printed by a long press while idle ("" = none), unless
    // printer.cfg sets [gcode_macro _BUTTON] variable_hold_file
    MiniUi(UiBackend &backend, std::string button_file);
    ~MiniUi();
    MiniUi(const MiniUi &) = delete;
    MiniUi &operator=(const MiniUi &) = delete;

    void create();
    void update();
    // Button events (from the board's button handler)
    void press();
    void hold();
    // While the button is held: 0 (none) .. 1 (hold reached); shows a bar
    void holding(float fraction);
    // Button held while the board starts: reset the WiFi settings after
    // kWifiResetHoldMs.  reset_holding: 0..1 while held, < 0 let go early;
    // reset_hold: the time is reached (erases the saved network)
    void reset_holding(float fraction);
    void reset_hold();

private:
    struct Widgets;
    UiBackend &backend_;
    std::string button_file_;
    Widgets *w_;
    struct _lv_timer_t *timer_ = nullptr;
    uint32_t last_seq_ = 0, last_error_seq_ = 0, ticks_ = 0;
    bool first_update_ = true;
    PrinterSnapshot snap_;
    uint32_t info_until_ = 0;  // idle: status shown until (ms)
    uint32_t next_blink_ = 0, blink_end_ = 0, rand_ = 12345;
    float hold_ = 0.f;
    bool idle_ = false;
    void apply(const PrinterSnapshot &s);
    const std::string &hold_file(const PrinterSnapshot &s) const {
        return s.hold_file_set ? s.hold_file : button_file_;
    }
    void show_face(bool on);
    void draw_face();
    static void on_face_timer(struct _lv_timer_t *t);
    void flash(const std::string &msg, uint32_t color);
    static void on_timer(struct _lv_timer_t *t);
};

} // namespace kl
