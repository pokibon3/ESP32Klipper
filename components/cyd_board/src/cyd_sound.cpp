// CYD speaker (see cyd_sound.hpp).
//
// GPIO26 is the ESP32's DAC channel 2.  A sine table of a whole number of
// periods is played cyclically by DMA; its amplitude sets the volume (a
// square wave's duty did not: the amplifier and the harmonics kept it as
// loud).  Silence is a table at the mid level.
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "cyd_board/cyd_sound.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "driver/dac_continuous.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "sdkconfig.h"

namespace cyd {

namespace {

constexpr uint32_t RATE = 40000;  // samples per second
// Table length (whole periods).  Changing the table waits for the DMA to
// finish the current pass, so a pass sets the shortest sound: 160 samples
// = 4 ms (the pitch is then off by up to ~0.3 %)
constexpr int MAX_SAMPLES = 160;
constexpr int MID = 128;

struct Item {
    Note note;
    int amplitude; // 0..127
};

QueueHandle_t queue;
dac_continuous_handle_t dac;
uint8_t table[MAX_SAMPLES];

void
output(int hz, int amplitude)
{
    int n;
    if (hz <= 0 || amplitude <= 0) {
        n = 64;
        memset(table, MID, n);
    } else {
        // k periods in n samples
        int k = (int)lround((double)hz * MAX_SAMPLES / RATE);
        if (k < 1)
            k = 1;
        n = (int)lround((double)k * RATE / hz);
        if (n > MAX_SAMPLES) {
            k--;
            n = (int)lround((double)k * RATE / hz);
        }
        for (int i = 0; i < n; i++)
            table[i] = (uint8_t)(MID + lround(amplitude
                                              * sin(2. * M_PI * k * i / n)));
    }
    dac_continuous_write_cyclically(dac, table, n, nullptr);
}

void
player(void *)
{
    Item it;
    for (;;) {
        xQueueReceive(queue, &it, portMAX_DELAY);
        output(it.note.hz, it.amplitude);
        vTaskDelay(pdMS_TO_TICKS(it.note.ms));
        // Silence unless the next note follows at once
        if (uxQueueMessagesWaiting(queue) == 0)
            output(0, 0);
    }
}

} // namespace

bool
sound_init()
{
#if CONFIG_CYD_SPEAKER_GPIO == 26
    if (queue)
        return true;
    dac_continuous_config_t c = {};
    c.chan_mask = DAC_CHANNEL_MASK_CH1; // DAC channel 2 = GPIO26
    c.desc_num = 4;
    c.buf_size = 1024;
    c.freq_hz = RATE;
    c.offset = 0;
    c.clk_src = DAC_DIGI_CLK_SRC_DEFAULT;
    c.chan_mode = DAC_CHANNEL_MODE_SIMUL;
    if (dac_continuous_new_channels(&c, &dac) != ESP_OK
        || dac_continuous_enable(dac) != ESP_OK) {
        printf("cyd: speaker DAC init failed\n");
        return false;
    }
    output(0, 0);
    queue = xQueueCreate(32, sizeof(Item));
    return xTaskCreate(player, "sound", 3072, nullptr, 3, nullptr) == pdPASS;
#else
    return false; // only GPIO26 has the DAC
#endif
}

void
play(const Note *notes, size_t n, int volume)
{
    if (!queue)
        return;
    int amplitude = 127 * CONFIG_CYD_SPEAKER_VOLUME / 100 * volume / 100;
    for (size_t i = 0; i < n; i++) {
        Item it = {notes[i], amplitude};
        if (xQueueSend(queue, &it, 0) != pdTRUE)
            break;
    }
}

} // namespace cyd
