// JC3248W535 display (AXS15231B, QSPI) and touch for LVGL 8, and the LVGL
// task (see jc3248_display.hpp).
//
// Panel protocol (as LovyanGFX's Panel_AMOLED, used by the kiwiSDR client
// on this board): a command is 0x02, 0x00, cmd, 0x00 on one line, then its
// parameters on one line; pixels are 0x32, 0x00, 0x2C, 0x00 on one line,
// then the data on four lines.  A whole frame goes out with CS held low
// (the panel ignores windows of partial updates).
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "jc3248_board/jc3248_display.hpp"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <utility>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/sdspi_host.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdmmc_cmd.h"
#include "lvgl.h"
#include "sdkconfig.h"

extern "C" uint32_t
lv_port_tick_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

namespace jc3248 {

namespace {

// Screen (landscape, LVGL) and panel (portrait) sizes
constexpr int W = 480, H = 320;
constexpr int PW = 320, PH = 480;

constexpr gpio_num_t LCD_CS = GPIO_NUM_45, LCD_CLK = GPIO_NUM_47,
                     LCD_D0 = GPIO_NUM_21, LCD_D1 = GPIO_NUM_48,
                     LCD_D2 = GPIO_NUM_40, LCD_D3 = GPIO_NUM_39,
                     LCD_BL = GPIO_NUM_1;
constexpr gpio_num_t TP_SDA = GPIO_NUM_4, TP_SCL = GPIO_NUM_8;
constexpr uint8_t TP_ADDR = 0x3B;
constexpr gpio_num_t SD_CS = GPIO_NUM_10, SD_MOSI = GPIO_NUM_11,
                     SD_SCK = GPIO_NUM_12, SD_MISO = GPIO_NUM_13;

spi_device_handle_t lcd;
i2c_master_bus_handle_t i2c_bus;
i2c_master_dev_handle_t tp;
lv_disp_drv_t disp_drv;
lv_disp_draw_buf_t draw_buf;
lv_indev_drv_t indev_drv;
lv_color_t *frame;           // W x H, PSRAM (LVGL direct mode)
uint16_t *chunk_buf[2];      // panel rows, internal DMA RAM
int chunk_rows;
std::function<void()> build_fn;
UiTaskConfig task_cfg;
std::atomic<uint64_t> busy_us{0};
std::atomic<uint32_t> flushes{0};
UiMemory memory;
lv_obj_t *touch_dot;

/****************************************************************
 * AXS15231B display
 ****************************************************************/

void
lcd_cmd(uint8_t cmd, const uint8_t *data, size_t len)
{
    uint8_t buf[32];
    if (len > sizeof(buf))
        len = sizeof(buf);
    if (len)
        memcpy(buf, data, len);
    spi_transaction_t t = {};
    t.cmd = 0x02;
    t.addr = (uint32_t)cmd << 8;
    t.length = len * 8;
    t.tx_buffer = len ? buf : nullptr;
    spi_device_polling_transmit(lcd, &t);
}

// Init sequence: Arduino_GFX axs15231b_320480_type1_init_operations (as in
// the kiwiSDR client's lgfx_jc4832w535.hpp).  cmd, count, parameters...
const uint8_t kInit[] = {
    0xA0, 17, 0xC0, 0x10, 0x00, 0x02, 0x00, 0x00, 0x04, 0x3F, 0x20, 0x05,
              0x3F, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00,
    0xA2, 31, 0x30, 0x3C, 0x24, 0x14, 0xD0, 0x20, 0xFF, 0xE0, 0x40, 0x19,
              0x80, 0x80, 0x80, 0x20, 0xF9, 0x10, 0x02, 0xFF, 0xFF, 0xF0,
              0x90, 0x01, 0x32, 0xA0, 0x91, 0xE0, 0x20, 0x7F, 0xFF, 0x00,
              0x5A,
    0xD0, 30, 0xE0, 0x40, 0x51, 0x24, 0x08, 0x05, 0x10, 0x01, 0x20, 0x15,
              0xC2, 0x42, 0x22, 0x22, 0xAA, 0x03, 0x10, 0x12, 0x60, 0x14,
              0x1E, 0x51, 0x15, 0x00, 0x8A, 0x20, 0x00, 0x03, 0x3A, 0x12,
    0xA3, 22, 0xA0, 0x06, 0xAA, 0x00, 0x08, 0x02, 0x0A, 0x04, 0x04, 0x04,
              0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x00,
              0x55, 0x55,
    0xC1, 30, 0x31, 0x04, 0x02, 0x02, 0x71, 0x05, 0x24, 0x55, 0x02, 0x00,
              0x41, 0x00, 0x53, 0xFF, 0xFF, 0xFF, 0x4F, 0x52, 0x00, 0x4F,
              0x52, 0x00, 0x45, 0x3B, 0x0B, 0x02, 0x0D, 0x00, 0xFF, 0x40,
    0xC3, 11, 0x00, 0x00, 0x00, 0x50, 0x03, 0x00, 0x00, 0x00, 0x01, 0x80,
              0x01,
    0xC4, 29, 0x00, 0x24, 0x33, 0x80, 0x00, 0xEA, 0x64, 0x32, 0xC8, 0x64,
              0xC8, 0x32, 0x90, 0x90, 0x11, 0x06, 0xDC, 0xFA, 0x00, 0x00,
              0x80, 0xFE, 0x10, 0x10, 0x00, 0x0A, 0x0A, 0x44, 0x50,
    0xC5, 23, 0x18, 0x00, 0x00, 0x03, 0xFE, 0x3A, 0x4A, 0x20, 0x30, 0x10,
              0x88, 0xDE, 0x0D, 0x08, 0x0F, 0x0F, 0x01, 0x3A, 0x4A, 0x20,
              0x10, 0x10, 0x00,
    0xC6, 20, 0x05, 0x0A, 0x05, 0x0A, 0x00, 0xE0, 0x2E, 0x0B, 0x12, 0x22,
              0x12, 0x22, 0x01, 0x03, 0x00, 0x3F, 0x6A, 0x18, 0xC8, 0x22,
    0xC7, 20, 0x50, 0x32, 0x28, 0x00, 0xA2, 0x80, 0x8F, 0x00, 0x80, 0xFF,
              0x07, 0x11, 0x9C, 0x67, 0xFF, 0x24, 0x0C, 0x0D, 0x0E, 0x0F,
    0xC9,  4, 0x33, 0x44, 0x44, 0x01,
    0xCF, 27, 0x2C, 0x1E, 0x88, 0x58, 0x13, 0x18, 0x56, 0x18, 0x1E, 0x68,
              0x88, 0x00, 0x65, 0x09, 0x22, 0xC4, 0x0C, 0x77, 0x22, 0x44,
              0xAA, 0x55, 0x08, 0x08, 0x12, 0xA0, 0x08,
    0xD5, 30, 0x40, 0x8E, 0x8D, 0x01, 0x35, 0x04, 0x92, 0x74, 0x04, 0x92,
              0x74, 0x04, 0x08, 0x6A, 0x04, 0x46, 0x03, 0x03, 0x03, 0x03,
              0x82, 0x01, 0x03, 0x00, 0xE0, 0x51, 0xA1, 0x00, 0x00, 0x00,
    0xD6, 30, 0x10, 0x32, 0x54, 0x76, 0x98, 0xBA, 0xDC, 0xFE, 0x93, 0x00,
              0x01, 0x83, 0x07, 0x07, 0x00, 0x07, 0x07, 0x00, 0x03, 0x03,
              0x03, 0x03, 0x03, 0x03, 0x00, 0x84, 0x00, 0x20, 0x01, 0x00,
    0xD7, 19, 0x03, 0x01, 0x0B, 0x09, 0x0F, 0x0D, 0x1E, 0x1F, 0x18, 0x1D,
              0x1F, 0x19, 0x40, 0x8E, 0x04, 0x00, 0x20, 0xA0, 0x1F,
    0xD8, 12, 0x02, 0x00, 0x0A, 0x08, 0x0E, 0x0C, 0x1E, 0x1F, 0x18, 0x1D,
              0x1F, 0x19,
    0xD9, 12, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F,
              0x1F, 0x1F,
    0xDD, 12, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F,
              0x1F, 0x1F,
    0xDF,  8, 0x44, 0x73, 0x4B, 0x69, 0x00, 0x0A, 0x02, 0x90,
    0xE0, 17, 0x3B, 0x28, 0x10, 0x16, 0x0C, 0x06, 0x11, 0x28, 0x5C, 0x21,
              0x0D, 0x35, 0x13, 0x2C, 0x33, 0x28, 0x0D,
    0xE1, 17, 0x37, 0x28, 0x10, 0x16, 0x0B, 0x06, 0x11, 0x28, 0x5C, 0x21,
              0x0D, 0x35, 0x14, 0x2C, 0x33, 0x28, 0x0F,
    0xE2, 17, 0x3B, 0x07, 0x12, 0x18, 0x0E, 0x0D, 0x17, 0x35, 0x44, 0x32,
              0x0C, 0x14, 0x14, 0x36, 0x3A, 0x2F, 0x0D,
    0xE3, 17, 0x37, 0x07, 0x12, 0x18, 0x0E, 0x0D, 0x17, 0x35, 0x44, 0x32,
              0x0C, 0x14, 0x14, 0x36, 0x32, 0x2F, 0x0F,
    0xE4, 17, 0x3B, 0x07, 0x12, 0x18, 0x0E, 0x0D, 0x17, 0x39, 0x44, 0x2E,
              0x0C, 0x14, 0x14, 0x36, 0x3A, 0x2F, 0x0D,
    0xE5, 17, 0x37, 0x07, 0x12, 0x18, 0x0E, 0x0D, 0x17, 0x39, 0x44, 0x2E,
              0x0C, 0x14, 0x14, 0x36, 0x3A, 0x2F, 0x0F,
    0xA4, 16, 0x85, 0x85, 0x95, 0x82, 0xAF, 0xAA, 0xAA, 0x80, 0x10, 0x30,
              0x40, 0x40, 0x20, 0xFF, 0x60, 0x30,
    0xA4,  4, 0x85, 0x85, 0x95, 0x85,
    0xBB,  8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

bool
lcd_init()
{
    spi_bus_config_t bus = {};
    bus.sclk_io_num = LCD_CLK;
    bus.data0_io_num = LCD_D0;
    bus.data1_io_num = LCD_D1;
    bus.data2_io_num = LCD_D2;
    bus.data3_io_num = LCD_D3;
    bus.data4_io_num = bus.data5_io_num = bus.data6_io_num = bus.data7_io_num
        = -1;
    bus.max_transfer_sz = PW * 2 * chunk_rows;
    bus.flags = SPICOMMON_BUSFLAG_MASTER | SPICOMMON_BUSFLAG_QUAD;
    if (spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO) != ESP_OK)
        return false;
    spi_device_interface_config_t dev = {};
    dev.command_bits = 8;
    dev.address_bits = 24;
    dev.mode = 0;
    dev.clock_speed_hz = CONFIG_JC3248_LCD_PCLK_MHZ * 1000 * 1000;
    dev.spics_io_num = LCD_CS;
    dev.queue_size = 2;
    dev.flags = SPI_DEVICE_HALFDUPLEX;
    if (spi_bus_add_device(SPI2_HOST, &dev, &lcd) != ESP_OK)
        return false;

    for (size_t i = 0; i < sizeof(kInit);) {
        uint8_t cmd = kInit[i], n = kInit[i + 1];
        lcd_cmd(cmd, &kInit[i + 2], n);
        i += 2 + n;
    }
    lcd_cmd(0x11, nullptr, 0); // sleep out
    vTaskDelay(pdMS_TO_TICKS(200));
    lcd_cmd(0x29, nullptr, 0); // display on
    vTaskDelay(pdMS_TO_TICKS(100));
    // As LovyanGFX does after its init list
#if CONFIG_JC3248_LCD_INVERT
    lcd_cmd(0x21, nullptr, 0);
#else
    lcd_cmd(0x20, nullptr, 0);
#endif
    const uint8_t colmod = 0x55; // 16 bits per pixel
    lcd_cmd(0x3A, &colmod, 1);
    const uint8_t madctl = 0x00; // panel order; turned in software
    lcd_cmd(0x36, &madctl, 1);
    return true;
}

// Panel rows [row0, row0 + n) from the landscape frame (LVGL's byte order
// is already the panel's: LV_COLOR_16_SWAP)
void
rotate_rows(uint16_t *out, int row0, int n)
{
    const uint16_t *fb = (const uint16_t *)frame;
    for (int px = 0; px < PW; px++) {
#if CONFIG_JC3248_ROTATION_270
        // screen x = 479 - panel y, screen y = panel x
        const uint16_t *src = fb + px * W + (W - 1 - row0);
        for (int r = 0; r < n; r++)
            out[r * PW + px] = src[-r];
#else
        // screen x = panel y, screen y = 319 - panel x
        const uint16_t *src = fb + (H - 1 - px) * W + row0;
        for (int r = 0; r < n; r++)
            out[r * PW + px] = src[r];
#endif
    }
}

void
send_frame()
{
    uint8_t win[4];
    win[0] = 0, win[1] = 0, win[2] = (PW - 1) >> 8, win[3] = (PW - 1) & 0xff;
    lcd_cmd(0x2A, win, 4);
    win[2] = (PH - 1) >> 8, win[3] = (PH - 1) & 0xff;
    lcd_cmd(0x2B, win, 4);

    spi_device_acquire_bus(lcd, portMAX_DELAY);
    spi_transaction_ext_t t[2] = {};
    int nchunks = (PH + chunk_rows - 1) / chunk_rows;
    int queued = 0;
    for (int c = 0; c < nchunks; c++) {
        int b = c & 1;
        if (queued == 2) { // buffer b is still being sent: wait for it
            spi_transaction_t *done;
            spi_device_get_trans_result(lcd, &done, portMAX_DELAY);
            queued--;
        }
        int row0 = c * chunk_rows;
        int n = PH - row0 < chunk_rows ? PH - row0 : chunk_rows;
        rotate_rows(chunk_buf[b], row0, n);
        spi_transaction_ext_t &x = t[b];
        x = {};
        x.base.flags = SPI_TRANS_MODE_QIO;
        if (c == 0) {
            x.base.cmd = 0x32; // pixels on four lines
            x.base.addr = 0x2C << 8;
        } else {
            // continuing the same write: no command or address
            x.base.flags |= SPI_TRANS_VARIABLE_CMD | SPI_TRANS_VARIABLE_ADDR;
            x.command_bits = 0;
            x.address_bits = 0;
        }
        if (c != nchunks - 1)
            x.base.flags |= SPI_TRANS_CS_KEEP_ACTIVE;
        x.base.length = (size_t)n * PW * 16;
        x.base.tx_buffer = chunk_buf[b];
        spi_device_queue_trans(lcd, &x.base, portMAX_DELAY);
        queued++;
    }
    while (queued--) {
        spi_transaction_t *done;
        spi_device_get_trans_result(lcd, &done, portMAX_DELAY);
    }
    spi_device_release_bus(lcd);
}

void
flush_cb(lv_disp_drv_t *drv, const lv_area_t *, lv_color_t *)
{
    // Direct mode: LVGL has drawn the changed areas into the frame; send
    // it once all of them are done
    if (lv_disp_flush_is_last(drv)) {
        send_frame();
        flushes++;
    }
    lv_disp_flush_ready(drv);
}

/****************************************************************
 * Touch (AXS15231B, I2C)
 ****************************************************************/

bool
touch_init()
{
    i2c_master_bus_config_t bc = {};
    bc.i2c_port = I2C_NUM_0;
    bc.sda_io_num = TP_SDA;
    bc.scl_io_num = TP_SCL;
    bc.clk_source = I2C_CLK_SRC_DEFAULT;
    bc.glitch_ignore_cnt = 7;
    bc.flags.enable_internal_pullup = true;
    if (i2c_new_master_bus(&bc, &i2c_bus) != ESP_OK)
        return false;
    i2c_device_config_t dc = {};
    dc.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dc.device_address = TP_ADDR;
    dc.scl_speed_hz = 400000;
    return i2c_master_bus_add_device(i2c_bus, &dc, &tp) == ESP_OK;
}

// Touch point in panel coordinates (portrait); false when not touched
bool
touch_read(int *x, int *y)
{
    static const uint8_t cmd[11] = {0xB5, 0xAB, 0xA5, 0x5A, 0x00, 0x00,
                                    0x00, 0x08, 0x00, 0x00, 0x00};
    uint8_t b[8] = {};
    if (!tp || i2c_master_transmit(tp, cmd, sizeof(cmd), 20) != ESP_OK
        || i2c_master_receive(tp, b, sizeof(b), 20) != ESP_OK)
        return false;
    // b[1] = points, b[2..5] = X / Y (12 bits)
    if (b[1] == 0 || b[1] > 2)
        return false;
    int tx = ((b[2] & 0x0F) << 8) | b[3];
    int ty = ((b[4] & 0x0F) << 8) | b[5];
    if (tx >= PW || ty >= PH)
        return false;
    *x = tx;
    *y = ty;
    return true;
}

void
touch_cb(lv_indev_drv_t *, lv_indev_data_t *data)
{
    static int last_x, last_y;
    data->state = LV_INDEV_STATE_REL;
    int px, py;
    if (touch_read(&px, &py)) {
#if CONFIG_JC3248_ROTATION_270
        last_x = W - 1 - py;
        last_y = px;
#else
        last_x = py;
        last_y = H - 1 - px;
#endif
        data->state = LV_INDEV_STATE_PR;
        if (touch_dot) {
            lv_obj_set_pos(touch_dot, last_x - 4, last_y - 4);
            lv_obj_clear_flag(touch_dot, LV_OBJ_FLAG_HIDDEN);
        }
    }
    data->point.x = last_x;
    data->point.y = last_y;
}

/****************************************************************
 * LVGL task
 ****************************************************************/

void
ui_task(void *)
{
    size_t heap0 = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    chunk_rows = task_cfg.lines > 0 ? task_cfg.lines : 16;
    for (auto &b : chunk_buf)
        b = (uint16_t *)heap_caps_malloc(PW * 2 * chunk_rows,
                                         MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    frame = (lv_color_t *)heap_caps_calloc(W * H, sizeof(lv_color_t),
                                           MALLOC_CAP_SPIRAM);
    gpio_config_t bl = {};
    bl.pin_bit_mask = 1ULL << LCD_BL;
    bl.mode = GPIO_MODE_OUTPUT;
    gpio_config(&bl);
    gpio_set_level(LCD_BL, 0);
    if (!chunk_buf[0] || !chunk_buf[1] || !frame || !lcd_init()) {
        printf("jc3248: display init failed\n");
        vTaskDelete(nullptr);
        return;
    }
    if (!touch_init())
        printf("jc3248: touch init failed\n");

    lv_init();
    lv_disp_draw_buf_init(&draw_buf, frame, nullptr, W * H);
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = W;
    disp_drv.ver_res = H;
    disp_drv.flush_cb = flush_cb;
    disp_drv.draw_buf = &draw_buf;
    disp_drv.direct_mode = 1;
    lv_disp_drv_register(&disp_drv);

    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = touch_cb;
    if (task_cfg.on_click)
        indev_drv.feedback_cb = [](lv_indev_drv_t *, uint8_t code) {
            if (code == LV_EVENT_CLICKED)
                task_cfg.on_click();
        };
    lv_indev_drv_register(&indev_drv);

    size_t heap1 = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    if (build_fn)
        build_fn();
#if CONFIG_JC3248_TOUCH_SHOW
    touch_dot = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(touch_dot);
    lv_obj_set_size(touch_dot, 9, 9);
    lv_obj_set_style_radius(touch_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(touch_dot, lv_color_hex(0xff00ff), 0);
    lv_obj_set_style_bg_opa(touch_dot, LV_OPA_COVER, 0);
    lv_obj_add_flag(touch_dot, LV_OBJ_FLAG_HIDDEN);
#endif
    lv_refr_now(nullptr);
    memory.drivers = heap0 - heap1;
    memory.screen = heap1 - heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    gpio_set_level(LCD_BL, 1); // after the first frame
    for (;;) {
        uint64_t t0 = esp_timer_get_time();
        uint32_t wait_ms = lv_timer_handler();
        busy_us += esp_timer_get_time() - t0;
        memory.stack_unused = uxTaskGetStackHighWaterMark(nullptr);
        if (wait_ms < 5)
            wait_ms = 5;
        if (wait_ms > 30)
            wait_ms = 30;
        vTaskDelay(pdMS_TO_TICKS(wait_ms));
    }
}

} // namespace

bool
mount_sd(const char *path, int mhz)
{
    spi_bus_config_t bus = {};
    bus.mosi_io_num = SD_MOSI;
    bus.miso_io_num = SD_MISO;
    bus.sclk_io_num = SD_SCK;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    bus.max_transfer_sz = 4096;
    esp_err_t e = spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_CH_AUTO);
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
        printf("microSD: SPI3 setup failed (%s)\n", esp_err_to_name(e));
        return false;
    }
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI3_HOST;
    host.max_freq_khz = mhz * 1000;
    sdspi_device_config_t dev = SDSPI_DEVICE_CONFIG_DEFAULT();
    dev.gpio_cs = SD_CS;
    dev.host_id = SPI3_HOST;
    esp_vfs_fat_mount_config_t mc = {};
    mc.format_if_mount_failed = false;
    mc.max_files = 4;
    mc.allocation_unit_size = 16 * 1024;
    sdmmc_card_t *card;
    e = esp_vfs_fat_sdspi_mount(path, &host, &dev, &mc, &card);
    if (e != ESP_OK) {
        printf("microSD: none (%s), using the internal storage\n",
               esp_err_to_name(e));
        return false;
    }
    printf("microSD: %s, %llu MB\n", card->cid.name,
           (unsigned long long)card->csd.capacity * card->csd.sector_size
               / (1024 * 1024));
    return true;
}

bool
start_ui(std::function<void()> build, const UiTaskConfig &cfg)
{
    build_fn = std::move(build);
    task_cfg = cfg;
    return xTaskCreatePinnedToCore(ui_task, "ui", cfg.stack, nullptr,
                                   cfg.priority, nullptr, cfg.core)
           == pdPASS;
}

uint64_t
ui_busy_us()
{
    return busy_us;
}

UiMemory
ui_memory()
{
    return memory;
}

uint32_t
ui_flushes()
{
    return flushes;
}

} // namespace jc3248
