// ESP32-S3-LCD2.8 display + touch for LVGL (same interface as cyd_board).
//
//   ESP32-S3-WROOM-1-N16R8 (16 MB flash, 8 MB octal PSRAM) on the ESP32_LCD
//   base board, MSP2807 module on J2:
//     ILI9341 240x320 (shown 320x240) on SPI2: SCLK 12, MOSI 11, CS 10,
//         DC 39, RST 38, BL 13 (the display's SDO is not connected)
//     XPT2046 touch (bit-banged, keeps SPI3 for the SD card):
//         CLK 14, DIN 47, DO 48, CS 21, IRQ 1
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#pragma once

#include <functional>

namespace lcd28 {

struct UiTaskConfig {
    int core = 0;      // klippy runs on core 1
    int priority = 2;  // below the klippy and step generation tasks
    int stack = 6144;
    int lines = 20;    // display lines in the draw buffer (320 * 2 bytes each,
                       // internal RAM)
};

// Start LVGL with the display and touch in a new task.  build() runs in
// that task after the drivers are ready; every LVGL call must be made from
// that task (build() can create LVGL timers for periodic work).
bool start_ui(std::function<void()> build,
              const UiTaskConfig &cfg = UiTaskConfig());

} // namespace lcd28
