// Pochitron2 Remote on the Guition JC3248W535: the plotter's touch screen
// (kl::PlotterUi, as on a JC3248W535 that runs the plotter itself) driving
// the plotter over WiFi through its Moonraker API.
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#include <cstdio>

#include "esp_event.h"
#include "esp_log.h"
#include "nvs_flash.h"

#include "jc3248_board/jc3248_display.hpp"
#include "plotter_remote/remote_backend.hpp"
#include "plotter_remote/remote_wifi.hpp"
#include "ui/plotter_ui.hpp"

static RemoteBackend backend("JC3248W535");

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
    rwifi::start();
    backend.start();
    jc3248::start_ui([] {
        static kl::PlotterUi ui(backend);
        ui.create();
    });
}
