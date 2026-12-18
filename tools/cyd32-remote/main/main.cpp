// Pochitron2 Remote on the ESP32-2432S032C (3.2 inch CYD with capacitive
// touch): the plotter's touch screen (kl::PlotterUi at 320x240, as on a CYD
// that runs the plotter itself) driving the plotter over WiFi through its
// Moonraker API.  The speaker clicks on touches and plays a tune when a
// print is done.  G-code files on the board's microSD card show as the
// folder "microSD" on the Files tab: printed or copied by an upload to the
// plotter; plotter files are copied to the card.
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#include <cmath>
#include <cstdio>

#include "esp_event.h"
#include "nvs_flash.h"

#include "cyd_board/cyd_display.hpp"
#include "cyd_board/cyd_sd.hpp"
#include "cyd_board/cyd_sound.hpp"
#include "plotter_remote/remote_backend.hpp"
#include "plotter_remote/remote_wifi.hpp"
#include "lvgl.h"
#include "ui/plotter_ui.hpp"

static RemoteBackend backend("ESP32-2432S032C");

// A short fanfare for a finished print: a rising arpeggio, a bounce and a
// held top note that fades out (the square wave has no envelope, so the
// last note is played in steps of falling volume)
static void
play_done()
{
    static const cyd::Note run[] = {
        {784, 70},  {0, 15}, {1047, 70}, {0, 15}, {1319, 70}, {0, 15},  // G5 C6 E6
        {1568, 150}, {0, 60},                                          // G6
        {1319, 70}, {0, 15}, {1568, 70}, {0, 15}};                     // E6 G6
    cyd::play(run, sizeof(run) / sizeof(run[0]));
    // C7, fading
    static const int fade[] = {100, 80, 60, 45, 32, 22, 14, 8, 4};
    for (int v : fade)
        cyd::beep(2093, 60, v);
}

// print_stats.state "printing" -> "complete" plays the fanfare once the
// head has stopped: "complete" comes when the file's last line is read,
// while the moves queued ahead (and M02's) are still running
static void
watch_print(lv_timer_t *)
{
    static std::string last;
    static bool waiting;
    static int still, polls;
    static double pos[3];
    kl::PrinterSnapshot s = backend.snapshot();
    const std::string &state = s.print.state;
    if (last == "printing" && state == "complete") {
        waiting = true;
        still = polls = 0;
    }
    if (state == "printing")
        waiting = false;
    last = state;
    if (!waiting)
        return;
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
        play_done();
    }
}

extern "C" void
app_main()
{
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    esp_event_loop_create_default();
    printf("Pochitron2 Remote (ESP32-2432S032C)\n");
    // The card before the display: they are on separate SPI buses
    if (cyd::mount_sd("/sd", 20, 2))
        backend.set_local_files("/sd", "microSD");
    rwifi::start();
    backend.start();
    cyd::sound_init();
    cyd::UiTaskConfig cfg;
    cfg.stack = 6144;
    cfg.lines = 16;
    cfg.on_click = [] { cyd::beep(4000, 3, 60); };
    cyd::start_ui([] {
        static kl::PlotterUi ui(backend);
        ui.create();
        lv_timer_create(watch_print, 250, nullptr);
    }, cfg);
}
