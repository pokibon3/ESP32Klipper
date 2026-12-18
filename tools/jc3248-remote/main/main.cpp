// Pochitron2 Remote on the Guition JC3248W535: the plotter's touch screen
// (kl::PlotterUi, as on a JC3248W535 that runs the plotter itself) driving
// the plotter over WiFi through its Moonraker API.  G-code files on the
// board's microSD card show as the folder "microSD" on the Files tab:
// printed or copied by an upload to the plotter; plotter files are copied
// to the card.  The speaker clicks on touches and plays a tune when a
// print is done.
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#include <cstdio>

#include "esp_event.h"
#include "esp_log.h"
#include "nvs_flash.h"

#include "jc3248_board/jc3248_display.hpp"
#include "jc3248_board/jc3248_sound.hpp"
#include "lvgl.h"
#include "plotter_remote/remote_backend.hpp"
#include "plotter_remote/remote_chime.hpp"
#include "plotter_remote/remote_wifi.hpp"
#include "ui/plotter_ui.hpp"

static RemoteBackend backend("JC3248W535");

// The fanfare once a print is done and the head has stopped
static void
watch_print(lv_timer_t *)
{
    if (rchime::print_done(backend.snapshot()))
        rchime::fanfare([](int hz, int ms, int v) { jc3248::beep(hz, ms, v); });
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
    printf("Pochitron2 Remote\n");
    // The card on SPI3, the display on its own bus
    if (jc3248::mount_sd("/sd"))
        backend.set_local_files("/sd", "microSD");
    rwifi::start();
    backend.start();
    jc3248::sound_init();
    jc3248::UiTaskConfig cfg;
    cfg.on_click = [] { jc3248::beep(4000, 3, 60); };
    jc3248::start_ui([] {
        static kl::PlotterUi ui(backend);
        ui.create();
        lv_timer_create(watch_print, 250, nullptr);
    }, cfg);
}
