// Guition JC3248W535 (also sold as JC4832W535) display + touch for LVGL
// (same interface as cyd_board and cores3_board).
//
//   ESP32-S3 N16R8 (16 MB flash, 8 MB octal PSRAM)
//   AXS15231B 320x480 on QSPI (SPI2): CS 45, CLK 47, D0-D3 21/48/40/39,
//   backlight GPIO1; shown in landscape (480x320), turned in software
//   Touch: the AXS15231B's controller on I2C (SDA 4, SCL 8, address 0x3B)
//   microSD on SPI3: CS 10, MOSI 11, SCK 12, MISO 13
//
// The panel does not take partial updates (or MADCTL rotation) reliably,
// so LVGL draws into a full frame in PSRAM and every refresh sends the
// whole frame, turned to the panel's portrait order (pin assignments and
// panel setup from the kiwiSDR client for this board).
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

namespace jc3248 {

struct UiTaskConfig {
    int core = 0;      // klippy runs on core 1
    int priority = 2;  // below the klippy and step generation tasks
    int stack = 6144;
    int lines = 16;    // panel rows per transfer (2 DMA buffers of 320 * 2
                       // bytes per row)
    // Called (in the LVGL task) when a touch clicks something: a click sound
    std::function<void()> on_click;
};

// Mount the microSD card at path (FAT); false without a card.
bool mount_sd(const char *path, int mhz = 20);

// Start LVGL with the display and touch in a new task; build() runs in
// that task (every LVGL call must be made from it).
bool start_ui(std::function<void()> build,
              const UiTaskConfig &cfg = UiTaskConfig());

uint64_t ui_busy_us();
uint32_t ui_flushes();

struct UiMemory {
    size_t drivers = 0, screen = 0, stack_unused = 0;
};
UiMemory ui_memory();

} // namespace jc3248
