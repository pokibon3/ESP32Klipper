// Status screen for small displays with one button (M5Stack AtomS3R,
// 128x128).  The printer is run from Mainsail; the screen shows the state,
// the network address (or the setup access point and its password), the
// job and the position, and the button does what a plotter needs at hand:
//
//   printing:  press = pause, hold = cancel
//   paused:    press = resume, hold = cancel
//   idle:      press = show the status for a while
//   shutdown:  hold = restart (FIRMWARE_RESTART)
//   held while the board starts (5 s): reset the WiFi settings
//
// Extra keys (G7 / G8 on the AtomS3R): held while idle, print their file
// from printer.cfg ([gcode_macro _BUTTON] variable_g7_file, g8_file).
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
    explicit MiniUi(UiBackend &backend);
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
    // Extra key `key` (e.g. "g8") held: print its file if idle;
    // key_holding: as holding(), for the key
    void key_hold(const std::string &key);
    void key_holding(float fraction);
    // Button held while the board starts: reset the WiFi settings after
    // kWifiResetHoldMs.  reset_holding: 0..1 while held, < 0 let go early;
    // reset_hold: the time is reached (erases the saved network)
    void reset_holding(float fraction);
    void reset_hold();

private:
    struct Widgets;
    UiBackend &backend_;
    Widgets *w_;
    struct _lv_timer_t *timer_ = nullptr;
    uint32_t last_seq_ = 0, last_error_seq_ = 0, ticks_ = 0;
    bool first_update_ = true;
    PrinterSnapshot snap_;
    uint32_t info_until_ = 0;  // idle: status shown until (ms)
    uint32_t next_blink_ = 0, blink_end_ = 0, rand_ = 12345;
    float hold_ = 0.f;
    bool key_bar_ = false; // holding() called for a key
    bool idle_ = false;
    void apply(const PrinterSnapshot &s);
    static std::string key_file(const PrinterSnapshot &s,
                                const std::string &key);
    void show_face(bool on);
    void draw_face();
    static void on_face_timer(struct _lv_timer_t *t);
    void flash(const std::string &msg, uint32_t color);
    static void on_timer(struct _lv_timer_t *t);
};

} // namespace kl
