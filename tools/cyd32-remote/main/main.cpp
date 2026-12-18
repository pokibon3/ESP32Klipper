// Pochitron2 Remote on the ESP32-2432S032C (3.2 inch CYD with capacitive
// touch): the plotter's touch screen (kl::PlotterUi at 320x240, as on a CYD
// that runs the plotter itself) driving the plotter over WiFi through its
// Moonraker API.  The speaker clicks on touches and plays a tune when a
// print is done.  G-code files on the board's microSD card show as the
// folder "microSD" on the Files tab: printed or copied by an upload to the
// plotter; plotter files are copied to the card.
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#include <cstdio>

#include "esp_event.h"
#include "nvs_flash.h"

#include "cyd_board/cyd_display.hpp"
#include "cyd_board/cyd_sd.hpp"
#include "cyd_board/cyd_sound.hpp"
#include "plotter_remote/remote_backend.hpp"
#include "plotter_remote/remote_chime.hpp"
#include "plotter_remote/remote_wifi.hpp"
#include "lvgl.h"
#include "ui/plotter_ui.hpp"

static RemoteBackend backend("ESP32-2432S032C");

// The fanfare once a print is done and the head has stopped
static void
watch_print(lv_timer_t *)
{
    if (rchime::print_done(backend.snapshot()))
        rchime::fanfare([](int hz, int ms, int v) { cyd::beep(hz, ms, v); });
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
