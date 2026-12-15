// AtomS3R display (ST7735S / GC9107), backlight (LP5562), button and the
// LVGL task (see atoms3r_display.hpp).
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "atoms3r_board/atoms3r_display.hpp"

#include <atomic>
#include <cstdio>
#include <initializer_list>
#include <utility>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_lcd_io_spi.h"
#include "esp_lcd_panel_io.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "sdkconfig.h"

extern "C" uint32_t
lv_port_tick_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

namespace atoms3r {

namespace {

constexpr int W = 128, H = 128;

constexpr gpio_num_t LCD_SCLK = GPIO_NUM_15, LCD_MOSI = GPIO_NUM_21,
                     LCD_CS = GPIO_NUM_14, LCD_DC = GPIO_NUM_42,
                     LCD_RST = GPIO_NUM_48;
constexpr gpio_num_t I2C_SDA = GPIO_NUM_45, I2C_SCL = GPIO_NUM_0;
constexpr uint8_t LP5562 = 0x30;
constexpr gpio_num_t BUTTON = GPIO_NUM_41;
constexpr spi_host_device_t HOST = SPI2_HOST;

esp_lcd_panel_io_handle_t lcd_io;
lv_disp_drv_t disp_drv;
lv_disp_draw_buf_t draw_buf;
std::function<void()> build_fn;
Button button;
UiTaskConfig task_cfg;
std::atomic<uint64_t> busy_us{0}, wait_us{0};
std::atomic<uint32_t> flushes{0};
TaskHandle_t ui_task_handle;
UiMemory memory;
const char *panel = "?";
int x_off, y_off; // panel memory offsets of the visible area

/****************************************************************
 * Backlight (LP5562, white channel)
 ****************************************************************/

void
backlight_init(uint8_t brightness)
{
    i2c_master_bus_config_t bc = {};
    bc.i2c_port = I2C_NUM_1;
    bc.sda_io_num = I2C_SDA;
    bc.scl_io_num = I2C_SCL;
    bc.clk_source = I2C_CLK_SRC_DEFAULT;
    bc.glitch_ignore_cnt = 7;
    bc.flags.enable_internal_pullup = true;
    i2c_master_bus_handle_t bus;
    if (i2c_new_master_bus(&bc, &bus) != ESP_OK) {
        printf("atoms3r: I2C setup failed\n");
        return;
    }
    i2c_device_config_t dc = {};
    dc.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dc.device_address = LP5562;
    dc.scl_speed_hz = 400000;
    i2c_master_dev_handle_t dev;
    if (i2c_master_bus_add_device(bus, &dc, &dev) != ESP_OK)
        return;
    auto wr = [&](uint8_t reg, uint8_t val) {
        uint8_t b[2] = {reg, val};
        return i2c_master_transmit(dev, b, 2, 50) == ESP_OK;
    };
    // As M5GFX: enable, internal clock, all LEDs from the I2C registers,
    // then the white (backlight) PWM
    bool ok = wr(0x00, 0x40);
    vTaskDelay(pdMS_TO_TICKS(1));
    ok &= wr(0x08, 0x01);
    ok &= wr(0x70, 0x00);
    ok &= wr(0x0E, brightness);
    if (!ok)
        printf("atoms3r: backlight (LP5562) not answering\n");
}

/****************************************************************
 * Display
 ****************************************************************/

// RDDID through the bidirectional data line: ST7735S 7C 89 F0 / 83 76 ..,
// GC9107 00 91 07 (M5GFX's probes).  The read may come one or two bits
// early (dummy clock), so the patterns are tried at a few shifts.
bool
read_is_gc9107()
{
    spi_device_interface_config_t dev = {};
    dev.command_bits = 8;
    dev.clock_speed_hz = 8 * 1000 * 1000;
    dev.mode = 0;
    dev.spics_io_num = LCD_CS;
    dev.queue_size = 1;
    dev.flags = SPI_DEVICE_3WIRE | SPI_DEVICE_HALFDUPLEX;
    spi_device_handle_t h;
    if (spi_bus_add_device(HOST, &dev, &h) != ESP_OK)
        return false;
    gpio_set_level(LCD_DC, 0);
    spi_transaction_t t = {};
    t.cmd = 0x04;
    t.rxlength = 32;
    t.flags = SPI_TRANS_USE_RXDATA;
    esp_err_t e = spi_device_polling_transmit(h, &t);
    spi_bus_remove_device(h);
    if (e != ESP_OK)
        return false;
    uint32_t raw = (uint32_t)t.rx_data[0] << 24 | (uint32_t)t.rx_data[1] << 16
                   | (uint32_t)t.rx_data[2] << 8 | t.rx_data[3];
    printf("atoms3r: display ID %02X %02X %02X %02X\n", t.rx_data[0],
           t.rx_data[1], t.rx_data[2], t.rx_data[3]);
    for (int s = 0; s <= 2; s++) {
        uint32_t v = raw << s;
        uint8_t b0 = v >> 24, b1 = v >> 16, b2 = v >> 8;
        if (b1 == 0x91 && b2 == 0x07 && b0 == 0x00)
            return true;
        if ((b0 == 0x7C && b1 == 0x89) || (b0 == 0x83 && b1 == 0x76))
            return false;
    }
    return false; // as M5GFX: ST7735S when unsure
}

void
lcd_cmd(int cmd, std::initializer_list<uint8_t> data)
{
    esp_lcd_panel_io_tx_param(lcd_io, cmd, data.size() ? data.begin() : nullptr,
                              data.size());
}

bool
on_color_done(esp_lcd_panel_io_handle_t, esp_lcd_panel_io_event_data_t *,
              void *ctx)
{
    lv_disp_flush_ready((lv_disp_drv_t *)ctx);
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR(ui_task_handle, &woken);
    return woken == pdTRUE;
}

bool
lcd_init()
{
    gpio_config_t out = {};
    out.pin_bit_mask = 1ULL << LCD_RST | 1ULL << LCD_DC;
    out.mode = GPIO_MODE_OUTPUT;
    gpio_config(&out);
    gpio_set_level(LCD_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(LCD_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(120));

    spi_bus_config_t bus = {};
    bus.sclk_io_num = LCD_SCLK;
    bus.mosi_io_num = LCD_MOSI;
    bus.miso_io_num = -1;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    bus.max_transfer_sz = W * 2 * task_cfg.lines + 8;
    if (spi_bus_initialize(HOST, &bus, SPI_DMA_CH_AUTO) != ESP_OK)
        return false;

#if CONFIG_ATOMS3R_PANEL_GC9107
    bool gc = true;
#elif CONFIG_ATOMS3R_PANEL_ST7735S
    bool gc = false;
#else
    bool gc = read_is_gc9107();
#endif
    panel = gc ? "GC9107" : "ST7735S";

    esp_lcd_panel_io_spi_config_t io = {};
    io.cs_gpio_num = LCD_CS;
    io.dc_gpio_num = LCD_DC;
    io.spi_mode = 0;
    io.pclk_hz = 40 * 1000 * 1000;
    io.trans_queue_depth = 4;
    io.on_color_trans_done = on_color_done;
    io.user_ctx = &disp_drv;
    io.lcd_cmd_bits = 8;
    io.lcd_param_bits = 8;
    if (esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)HOST, &io, &lcd_io)
        != ESP_OK)
        return false;

    // Orientation and offsets as M5GFX's rotation 0 (CONFIG_ATOMS3R_FLIP:
    // rotation 2); BGR
    uint8_t madctl;
    if (gc) {
        // GC9107: 128x160 memory, the visible rows from 32
        static const struct {
            uint8_t cmd, n, d[14];
        } init[] = {
            {0xB0, 1, {0xC0}}, {0xB2, 1, {0x2F}}, {0xB3, 1, {0x03}},
            {0xB6, 1, {0x19}}, {0xB7, 1, {0x01}}, {0xAC, 1, {0xCB}},
            {0xAB, 1, {0x0E}}, {0xB4, 1, {0x04}}, {0xA8, 1, {0x19}},
            {0xB8, 1, {0x08}}, {0xE8, 1, {0x24}}, {0xE9, 1, {0x48}},
            {0xEA, 1, {0x22}}, {0xC6, 1, {0x30}}, {0xC7, 1, {0x18}},
            {0xF0, 14, {0x01, 0x2b, 0x23, 0x3c, 0xb7, 0x12, 0x17, 0x60, 0x00,
                        0x06, 0x0c, 0x17, 0x12, 0x1f}},
            {0xF1, 14, {0x05, 0x2e, 0x2d, 0x44, 0xd6, 0x15, 0x17, 0xa0, 0x02,
                        0x0d, 0x0d, 0x1a, 0x18, 0x1f}},
        };
        lcd_cmd(0xFE, {});
        vTaskDelay(pdMS_TO_TICKS(5));
        lcd_cmd(0xEF, {});
        vTaskDelay(pdMS_TO_TICKS(5));
        for (auto &c : init)
            esp_lcd_panel_io_tx_param(lcd_io, c.cmd, c.d, c.n);
        lcd_cmd(0x3A, {0x55});
#if CONFIG_ATOMS3R_FLIP
        madctl = 0xC8;
        x_off = 0, y_off = 0;
#else
        madctl = 0x08;
        x_off = 0, y_off = 32;
#endif
        lcd_cmd(0x20, {}); // no inversion
    } else {
        // ST7735S: 132x132 memory
        lcd_cmd(0x01, {}); // software reset
        vTaskDelay(pdMS_TO_TICKS(150));
        lcd_cmd(0x11, {}); // sleep out
        vTaskDelay(pdMS_TO_TICKS(120));
        lcd_cmd(0xB1, {0x01, 0x2C, 0x2D});
        lcd_cmd(0xB2, {0x01, 0x2C, 0x2D});
        lcd_cmd(0xB3, {0x01, 0x2C, 0x2D, 0x01, 0x2C, 0x2D});
        lcd_cmd(0xB4, {0x07});
        lcd_cmd(0xC0, {0xA2, 0x02, 0x84});
        lcd_cmd(0xC1, {0xC5});
        lcd_cmd(0xC2, {0x0A, 0x00});
        lcd_cmd(0xC3, {0x8A, 0x2A});
        lcd_cmd(0xC4, {0x8A, 0xEE});
        lcd_cmd(0xC5, {0x0E});
        lcd_cmd(0x3A, {0x05});
#if CONFIG_ATOMS3R_FLIP
        madctl = 0x08;
        x_off = 2, y_off = 1;
#else
        madctl = 0xDC; // MY MX ML MH BGR
        x_off = 2, y_off = 3;
#endif
        lcd_cmd(0x21, {}); // inversion on
    }
    lcd_cmd(0x36, {madctl});
    if (gc) {
        lcd_cmd(0x11, {});
        vTaskDelay(pdMS_TO_TICKS(120));
    }
    lcd_cmd(0x13, {}); // normal display
    lcd_cmd(0x29, {}); // display on
    return true;
}

void
flush_cb(lv_disp_drv_t *, const lv_area_t *a, lv_color_t *px)
{
    int x1 = a->x1 + x_off, x2 = a->x2 + x_off;
    int y1 = a->y1 + y_off, y2 = a->y2 + y_off;
    lcd_cmd(0x2A, {(uint8_t)(x1 >> 8), (uint8_t)x1, (uint8_t)(x2 >> 8),
                   (uint8_t)x2});
    lcd_cmd(0x2B, {(uint8_t)(y1 >> 8), (uint8_t)y1, (uint8_t)(y2 >> 8),
                   (uint8_t)y2});
    size_t len = (size_t)(a->x2 - a->x1 + 1) * (a->y2 - a->y1 + 1) * 2;
    esp_lcd_panel_io_tx_color(lcd_io, 0x2C, px, len);
    flushes++;
}

void
wait_cb(lv_disp_drv_t *)
{
    uint64_t t0 = esp_timer_get_time();
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5));
    wait_us += esp_timer_get_time() - t0;
}

/****************************************************************
 * Button
 ****************************************************************/

void
poll_keys()
{
    struct State {
        bool down = false, held = false, armed = false;
        int64_t t_down = 0;
    };
    static std::vector<State> st;
    if (st.size() != button.keys.size())
        st.assign(button.keys.size(), State());
    int64_t t = esp_timer_get_time();
    for (size_t i = 0; i < button.keys.size(); i++) {
        const Key &k = button.keys[i];
        State &s = st[i];
        bool now = gpio_get_level((gpio_num_t)k.gpio) == 0;
        if (!s.armed) { // not pressed once since the start
            s.armed = !now;
            continue;
        }
        if (now && !s.down) {
            s.down = true;
            s.held = false;
            s.t_down = t;
        } else if (now && !s.held) {
            float f = (float)(t - s.t_down) / (k.hold_ms * 1000.f);
            if (k.holding)
                k.holding(f > 1.f ? 1.f : f);
            if (f >= 1.f) {
                s.held = true;
                if (k.holding)
                    k.holding(0.f);
                printf("atoms3r: key GPIO%d held\n", k.gpio);
                if (k.hold)
                    k.hold();
            }
        } else if (!now && s.down) {
            s.down = false;
            if (!s.held && k.holding)
                k.holding(0.f);
        }
    }
}

void
poll_button()
{
    static bool down = false, held = false, first = true;
    // 1: held since the board started, 2: its time reached
    static int boot = 0;
    static int64_t t_down;
    bool now = gpio_get_level(BUTTON) == 0;
    int64_t t = esp_timer_get_time();
    if (first) {
        first = false;
        printf("atoms3r: button %s at start\n", now ? "held" : "not held");
        if (now) {
            boot = 1;
            t_down = t;
        }
    }
    if (boot) {
        if (!now) {
            if (boot == 1 && button.boot_holding)
                button.boot_holding(-1.f);
            printf("atoms3r: button let go after %d ms (start-up hold)\n",
                   (int)((t - t_down) / 1000));
            boot = 0; // this press does nothing else
            return;
        }
        if (boot == 1) {
            float f = (float)(t - t_down) / (button.boot_hold_ms * 1000.f);
            if (button.boot_holding)
                button.boot_holding(f > 1.f ? 1.f : f);
            if (f >= 1.f) {
                boot = 2;
                if (button.boot_hold)
                    button.boot_hold();
            }
        }
        return;
    }
    if (now && !down) {
        down = true;
        held = false;
        t_down = t;
    } else if (now && down && !held) {
        float f = (float)(t - t_down) / (CONFIG_ATOMS3R_HOLD_MS * 1000.f);
        // The bar shows after a short press would have ended
        if (button.holding)
            button.holding(f > 0.15f ? (f > 1.f ? 1.f : f) : 0.f);
        if (f >= 1.f) {
            held = true;
            if (button.holding)
                button.holding(0.f);
            if (button.hold)
                button.hold();
        }
    } else if (!now && down) {
        down = false;
        if (button.holding)
            button.holding(0.f);
        // Short press (debounced)
        if (!held && t - t_down > 30000 && button.press)
            button.press();
    }
}

void
ui_task(void *)
{
    ui_task_handle = xTaskGetCurrentTaskHandle();
    size_t heap0 = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    lv_init();
    if (!lcd_init()) {
        printf("atoms3r: display init failed\n");
        vTaskDelete(nullptr);
        return;
    }
    printf("atoms3r: display %s\n", panel);
    gpio_config_t in = {};
    in.pin_bit_mask = 1ULL << BUTTON;
    in.mode = GPIO_MODE_INPUT;
    in.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&in);
    for (const Key &k : button.keys) {
        gpio_config_t kc = {};
        kc.pin_bit_mask = 1ULL << k.gpio;
        kc.mode = GPIO_MODE_INPUT;
        kc.pull_up_en = GPIO_PULLUP_ENABLE;
        gpio_config(&kc);
    }

    size_t buf_px = W * task_cfg.lines;
    auto *buf = (lv_color_t *)heap_caps_malloc(
        buf_px * sizeof(lv_color_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    lv_disp_draw_buf_init(&draw_buf, buf, nullptr, buf_px);
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = W;
    disp_drv.ver_res = H;
    disp_drv.flush_cb = flush_cb;
    disp_drv.wait_cb = wait_cb;
    disp_drv.draw_buf = &draw_buf;
    lv_disp_drv_register(&disp_drv);

    size_t heap1 = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    if (build_fn)
        build_fn();
    lv_refr_now(nullptr);
    memory.drivers = heap0 - heap1;
    memory.screen = heap1 - heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    backlight_init((uint8_t)CONFIG_ATOMS3R_BRIGHTNESS); // after the first frame
    for (;;) {
        uint64_t t0 = esp_timer_get_time();
        poll_button();
        poll_keys();
        uint32_t wait_ms = lv_timer_handler();
        busy_us += esp_timer_get_time() - t0;
        memory.stack_unused = uxTaskGetStackHighWaterMark(nullptr);
        if (wait_ms < 5)
            wait_ms = 5;
        if (wait_ms > 20) // the button is read here too
            wait_ms = 20;
        vTaskDelay(pdMS_TO_TICKS(wait_ms));
    }
}

} // namespace

bool
start_ui(std::function<void()> build, Button b, const UiTaskConfig &cfg)
{
    build_fn = std::move(build);
    button = std::move(b);
    task_cfg = cfg;
    return xTaskCreatePinnedToCore(ui_task, "ui", cfg.stack, nullptr,
                                   cfg.priority, nullptr, cfg.core)
           == pdPASS;
}

uint64_t
ui_busy_us()
{
    return busy_us - wait_us;
}

uint32_t
ui_flushes()
{
    return flushes;
}

UiMemory
ui_memory()
{
    return memory;
}

const char *
panel_name()
{
    return panel;
}

} // namespace atoms3r
