// M5Stack AtomS3R (ESP32-S3-PICO-1-N8R8: 8 MB flash, 8 MB octal PSRAM):
// 0.85" 128x128 display for LVGL and the button under it.
//
//   Display on SPI2: SCLK 15, MOSI 21, CS 14, DC 42, RST 48; controller
//   ST7735S (units from May 2026) or GC9107 (earlier), told apart by
//   their ID
//   Backlight: LP5562 LED driver on the internal I2C (SDA 45, SCL 0, 0x30)
//   Button: GPIO41 (low when pressed)
//   Extra keys: any free GPIO to GND (internal pull-up), e.g. G7 / G8 on
//   the header
//
// Pins and panel setup from M5GFX (board atoms3r).
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace atoms3r {

struct UiTaskConfig {
    int core = 0;      // klippy runs on core 1
    int priority = 2;  // below the klippy and step generation tasks
    int stack = 5120;
    int lines = 32;    // display lines per draw buffer (128 * 2 bytes each)
};

// Button events, called in the LVGL task: press (released before the hold
// time), hold (once, when the hold time is reached), holding (0..1 while
// held, 0 when released).  Held already when the board starts: none of
// those for that press, but boot_holding (0..1 over boot_hold_ms, < 0 when
// let go before) and boot_hold (once, when boot_hold_ms is reached).
// Extra key on a GPIO (to GND, low when pressed): hold (once, after
// hold_ms) and holding (0..1 while held, 0 when released).  A key held when
// the board starts does nothing until it is let go.
struct Key {
    int gpio = -1;
    uint32_t hold_ms = 1000;
    std::function<void()> hold;
    std::function<void(float)> holding;
};

struct Button {
    std::function<void()> press, hold;
    std::function<void(float)> holding;
    std::function<void(float)> boot_holding;
    std::function<void()> boot_hold;
    uint32_t boot_hold_ms = 5000;
    std::vector<Key> keys;
};

// Start LVGL with the display and the button in a new task; build() runs
// in that task (every LVGL call must be made from it).
bool start_ui(std::function<void()> build, Button button,
              const UiTaskConfig &cfg = UiTaskConfig());

uint64_t ui_busy_us();
uint32_t ui_flushes();

struct UiMemory {
    size_t drivers = 0, screen = 0, stack_unused = 0;
};
UiMemory ui_memory();

// Display controller found at start ("ST7735S" / "GC9107"), for the log
const char *panel_name();

} // namespace atoms3r
