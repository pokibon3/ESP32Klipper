// JC3248W535 speaker (see jc3248_sound.hpp).
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "jc3248_board/jc3248_sound.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>

#include "driver/i2s_std.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "sdkconfig.h"

namespace jc3248 {

namespace {

constexpr uint32_t RATE = 16000;   // samples per second
constexpr int FRAMES = 64;         // frames per write (4 ms)
constexpr int RAMP = 16;           // fade in and out (1 ms): no clicks
constexpr gpio_num_t BCLK = GPIO_NUM_42, LRCLK = GPIO_NUM_2,
                     DOUT = GPIO_NUM_41;

struct Item {
    Note note;
    int amplitude; // 0..32767
};

QueueHandle_t queue;
i2s_chan_handle_t tx;

// One note: whole frames, the same sample on both channels (the amplifier
// takes one of them); silence (hz 0) keeps the DMA fed
void
output(int hz, int amplitude, int ms)
{
    int total = (int)(RATE * ms / 1000);
    if (total < 1)
        total = 1;
    int16_t buf[FRAMES * 2];
    double step = hz > 0 ? 2. * M_PI * hz / RATE : 0.;
    for (int done = 0; done < total;) {
        int n = total - done < FRAMES ? total - done : FRAMES;
        for (int i = 0; i < n; i++) {
            int k = done + i;
            double a = 0.;
            if (hz > 0 && amplitude > 0) {
                a = amplitude * sin(step * k);
                int edge = k < total - 1 - k ? k : total - 1 - k;
                if (edge < RAMP)
                    a *= (double)edge / RAMP;
            }
            buf[2 * i] = buf[2 * i + 1] = (int16_t)lround(a);
        }
        size_t w;
        i2s_channel_write(tx, buf, n * 4, &w, portMAX_DELAY);
        done += n;
    }
}

void
player(void *)
{
    Item it;
    for (;;) {
        xQueueReceive(queue, &it, portMAX_DELAY);
        output(it.note.hz, it.amplitude, it.note.ms);
    }
}

} // namespace

bool
sound_init()
{
    if (queue)
        return true;
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0,
                                                      I2S_ROLE_MASTER);
    cc.dma_desc_num = 4;
    cc.dma_frame_num = FRAMES;
    cc.auto_clear = true; // silence when nothing is queued
    if (i2s_new_channel(&cc, &tx, nullptr) != ESP_OK) {
        printf("jc3248: speaker I2S channel failed\n");
        return false;
    }
    i2s_std_config_t sc = {};
    sc.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(RATE);
    sc.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                      I2S_SLOT_MODE_STEREO);
    sc.gpio_cfg.mclk = I2S_GPIO_UNUSED;
    sc.gpio_cfg.bclk = BCLK;
    sc.gpio_cfg.ws = LRCLK;
    sc.gpio_cfg.dout = DOUT;
    sc.gpio_cfg.din = I2S_GPIO_UNUSED;
    if (i2s_channel_init_std_mode(tx, &sc) != ESP_OK
        || i2s_channel_enable(tx) != ESP_OK) {
        printf("jc3248: speaker I2S init failed\n");
        return false;
    }
    queue = xQueueCreate(32, sizeof(Item));
    return xTaskCreate(player, "sound", 4096, nullptr, 3, nullptr) == pdPASS;
}

void
play(const Note *notes, size_t n, int volume)
{
    if (!queue)
        return;
    int amplitude = 32767 * CONFIG_JC3248_SPEAKER_VOLUME / 100 * volume / 100;
    for (size_t i = 0; i < n; i++) {
        Item it = {notes[i], amplitude};
        if (xQueueSend(queue, &it, 0) != pdTRUE)
            break;
    }
}

} // namespace jc3248
