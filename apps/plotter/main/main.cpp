// ESP32Klipper plotter firmware: Klipper host (printer.cfg from the board's
// storage) with
//   - CoreS3 (PLOTTER_NETWORK): Moonraker-compatible API for Mainsail over
//     WiFi
//   - CoreS3 also shows the touch screen of the CYD (PLOTTER_CORES3_SCREEN)
//   - CYD (PLOTTER_CYD): touch screen + G-code files on the microSD card
//   - CoreS3 microSD (PLOTTER_CORES3_SD): G-code files and printer.cfg on
//     the card, like the CYD (Mainsail uploads go there too)
//   - JC3248W535 (PLOTTER_BOARD_JC3248): as the CoreS3, with the 480x320
//     screen and its microSD card (PLOTTER_JC3248_SD)
//   - ESP32-S3-LCD2.8 (PLOTTER_BOARD_LCD28): as the CoreS3, on the
//     ESP32_LCD board with its SD card (PLOTTER_LCD28_SD)
//   - AtomS3R (PLOTTER_BOARD_ATOMS3R): Mainsail, a 128x128 status screen
//     and the button (pause / resume, hold: cancel); keys on G7 / G8
//     (held 1 s: print the file printer.cfg gives them)
//     (no WiFi: not enough RAM next to the plotter without PSRAM)
//
// Startup: storage (/data, microSD) -> WiFi (started, not waited for) ->
// printer.cfg -> HTTP server / UI -> WiFi joined (up to 20 s) -> MCU.
// When the MCU link shares the console (usbjtag / uart:0), the console is
// muted while the link runs (tools/sim_bridge.py relays it to the
// simulated MCU) and the IP address is printed before that.
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <sys/stat.h>

#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#if CONFIG_PLOTTER_CYD
#include "driver/sdspi_host.h"
#include "sdmmc_cmd.h"
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "klippy/files.hpp"
#include "klippy/printer.hpp"
#include "link_tests/m4_ui_demo.hpp"
#if CONFIG_PLOTTER_NETWORK
#include "moonraker/esp_server.hpp"
#include "moonraker/moonraker.hpp"
#include "wifi_setup.hpp"
#endif
#if CONFIG_PLOTTER_CYD
#include "cyd_board/cyd_display.hpp"
#include "cyd_board/cyd_sd.hpp"
namespace board = cyd;
#elif CONFIG_PLOTTER_BOARD_JC3248
#include "jc3248_board/jc3248_display.hpp"
namespace board = jc3248;
#elif CONFIG_PLOTTER_BOARD_LCD28
#include "lcd28_board/lcd28_display.hpp"
#include "lcd28_board/lcd28_sd.hpp"
namespace board = lcd28;
#elif CONFIG_PLOTTER_BOARD_ATOMS3R
#include "atoms3r_board/atoms3r_display.hpp"
#include "ui/mini_ui.hpp"
namespace board = atoms3r;
#elif CONFIG_PLOTTER_CORES3_SCREEN
#include "cores3_board/cores3_display.hpp"
namespace board = cores3;
#endif
#if CONFIG_PLOTTER_CORES3_SD
#include "cores3_board/cores3_display.hpp"
#endif
#if CONFIG_PLOTTER_CYD || CONFIG_PLOTTER_CORES3_SD \
    || CONFIG_PLOTTER_JC3248_SD || CONFIG_PLOTTER_LCD28_SD
#define PLOTTER_SD 1
#endif
#if CONFIG_PLOTTER_CYD || CONFIG_PLOTTER_CORES3_SCREEN \
    || CONFIG_PLOTTER_BOARD_JC3248 || CONFIG_PLOTTER_BOARD_LCD28 \
    || CONFIG_PLOTTER_BOARD_ATOMS3R
#define PLOTTER_SCREEN 1
#include "ui/boot_screen.hpp"
#include "ui/plotter_ui.hpp"
#endif

#include "mem_report.hpp"

extern const char sample_cfg[] asm("_binary_skr_pico_corexy_penplotter_cfg_start");

namespace kl {
uint64_t now_us() { return (uint64_t)esp_timer_get_time(); }
int64_t heap_free_bytes() { return heap_caps_get_free_size(MALLOC_CAP_8BIT); }
int64_t heap_min_free_bytes()
{
    return heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT);
}
void heap_monitor_start() { heap_caps_monitor_local_minimum_free_size_start(); }
int64_t heap_monitor_stop()
{
    int64_t v = heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT);
    heap_caps_monitor_local_minimum_free_size_stop();
    return v;
}
std::string task_report()
{
    static char buf[2048];
    vTaskList(buf);
    return buf;
}
} // namespace kl

static const char *TAG = "plotter";
static const char *DATA = "/data";
// Used at most: ~9 KB (CYD), 10.3 KB (ESP32-S3-LCD2.8, printing a file with
// macros and G28; tools: sdkconfig.mem)
static const uint32_t KLIPPY_STACK = 20480;

/****************************************************************
 * Storage
 ****************************************************************/

static bool
mount_storage()
{
    esp_vfs_fat_mount_config_t mc = {};
    mc.format_if_mount_failed = true;
    mc.max_files = 8;
    mc.allocation_unit_size = 4096;
    wl_handle_t wl;
    esp_err_t e = esp_vfs_fat_spiflash_mount_rw_wl(DATA, "storage", &mc, &wl);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "storage mount failed: %s", esp_err_to_name(e));
        return false;
    }
    for (const char *d : {"/data/config", "/data/gcodes", "/data/www"})
        mkdir(d, 0775);
    return true;
}

#if PLOTTER_SD
static const char *SD = "/sd";
#endif

#if CONFIG_PLOTTER_CORES3_SD
// microSD card next to the display on SPI2 (cores3_board)
static bool
mount_sd()
{
    return cores3::mount_sd(SD, CONFIG_PLOTTER_SD_MHZ);
}
#elif CONFIG_PLOTTER_JC3248_SD
// microSD card on SPI3 (jc3248_board)
static bool
mount_sd()
{
    return jc3248::mount_sd(SD, CONFIG_PLOTTER_SD_MHZ);
}
#elif CONFIG_PLOTTER_LCD28_SD
// SD card on SPI3 (lcd28_board)
static bool
mount_sd()
{
    return lcd28::mount_sd(SD, CONFIG_PLOTTER_SD_MHZ);
}
#elif CONFIG_PLOTTER_CYD
// microSD card on SPI3 (cyd_board)
static bool
mount_sd()
{
    if (cyd::mount_sd(SD, CONFIG_PLOTTER_SD_MHZ))
        return true;
    printf("microSD: using the internal storage\n");
    return false;
}

#endif

#if PLOTTER_SD
static bool
is_dir(const std::string &path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
#endif

static std::string
read_text(const std::string &path)
{
    std::string s;
    FILE *f = fopen(path.c_str(), "rb");
    if (!f)
        return s;
    char buf[1024];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
        s.append(buf, n);
    fclose(f);
    return s;
}


// Why the board started: shown at boot on the console and in Mainsail's
// console history, to tell a brownout from a crash afterwards
static const char *
reset_reason_text()
{
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power on";
    case ESP_RST_EXT: return "external reset pin";
    case ESP_RST_SW: return "software restart (FIRMWARE_RESTART etc.)";
    case ESP_RST_PANIC: return "CRASH (panic / exception)";
    case ESP_RST_INT_WDT: return "CRASH (interrupt watchdog)";
    case ESP_RST_TASK_WDT: return "CRASH (task watchdog)";
    case ESP_RST_WDT: return "CRASH (other watchdog)";
    case ESP_RST_DEEPSLEEP: return "wake from deep sleep";
    case ESP_RST_BROWNOUT: return "BROWNOUT (supply voltage dropped)";
    case ESP_RST_SDIO: return "SDIO reset";
    case ESP_RST_USB: return "USB reset (flashing / serial port opened)";
    case ESP_RST_JTAG: return "JTAG reset";
    case ESP_RST_EFUSE: return "eFuse error";
    case ESP_RST_PWR_GLITCH: return "power glitch";
    case ESP_RST_CPU_LOCKUP: return "CRASH (CPU lockup)";
    default: return "unknown";
    }
}

// FIRMWARE_RESTART, host side (after Printer::reset_mcu): start again
static void
restart_board()
{
    printf("restart\n");
    vTaskDelay(pdMS_TO_TICKS(300)); // let the MCU reset command go out
    esp_restart();
}

#if PLOTTER_SCREEN
/****************************************************************
 * Touch screen
 ****************************************************************/

#if CONFIG_PLOTTER_BOARD_ATOMS3R
static kl::MiniUi *mini;          // LVGL task
static bool wifi_reset_pending;   // button held through the start-up
#endif

static void
start_screen(kl::Printer &p, const std::string &gcode_dir)
{
#if CONFIG_PLOTTER_NETWORK
    // System -> WiFi on the screen
    struct Backend : kl::PrinterUiBackend {
        using kl::PrinterUiBackend::PrinterUiBackend;
        bool wifi_supported() override { return true; }
        std::string wifi_status() override { return wifi::status(); }
        std::vector<std::string> wifi_short_status() override {
            return wifi::short_status();
        }
        void wifi_scan_start() override { wifi::scan_start(); }
        bool wifi_scan_results(std::vector<kl::WifiNetwork> *out) override {
            return wifi::scan_results(out);
        }
        void wifi_connect(const std::string &ssid,
                          const std::string &password) override {
            wifi::join(ssid, password);
        }
        bool wifi_ap_mode() override { return wifi::ap_mode(); }
        void wifi_set_ap_mode(bool on) override { wifi::set_ap_mode(on); }
        bool wifi_qr(kl::WifiQr *q) override { return wifi::qr(q); }
        void wifi_forget() override { wifi::forget(); }
    };
    static Backend backend(p);
#else
    static kl::PrinterUiBackend backend(p);
#endif
    backend.restart_board = restart_board;
    backend.place = gcode_dir.compare(0, 3, "/sd") == 0
        ? kl::FilesPlace::SD_CARD : kl::FilesPlace::INTERNAL;
    static std::string files_line = "G-code files: " + gcode_dir;
    backend.info = [] {
        std::vector<std::string> l;
        char buf[96];
#if CONFIG_PLOTTER_CYD
        l.push_back("Board: CYD (ESP32), screen + microSD");
#elif CONFIG_PLOTTER_BOARD_JC3248
        l.push_back("Board: JC3248W535 (ESP32-S3)");
#elif CONFIG_PLOTTER_BOARD_LCD28
        l.push_back("Board: ESP32-S3-LCD2.8 (ESP32-S3)");
#elif CONFIG_PLOTTER_BOARD_ATOMS3R
        l.push_back("Board: AtomS3R (ESP32-S3)");
#else
        l.push_back("Board: " CONFIG_IDF_TARGET);
#endif
#if CONFIG_PLOTTER_NETWORK
        std::string host = wifi::host();
        snprintf(buf, sizeof(buf), "Mainsail: http://%s/",
                 host.empty() ? "(no WiFi)" : host.c_str());
        l.push_back(buf);
        if (wifi::ap_mode() || wifi::ip().empty()) {
            // Access point name and password (for the phone)
            std::string st = wifi::status();
            size_t nl = st.find('\n');
            l.push_back(wifi::ap_mode() ? st.substr(0, nl)
                        : nl == std::string::npos ? st : st.substr(nl + 1));
        }
#endif
        l.push_back(files_line);
        snprintf(buf, sizeof(buf), "RAM free %u KB (lowest %u KB)",
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)
                            / 1024));
        l.push_back(buf);
        long t = (long)(esp_timer_get_time() / 1000000);
        snprintf(buf, sizeof(buf), "Up %ld:%02ld:%02ld", t / 3600, t / 60 % 60,
                 t % 60);
        l.push_back(buf);
        return l;
    };
    // The display runs already (start_boot_screen): build the printer's
    // screen in its task, under the start-up screen
#if CONFIG_PLOTTER_BOARD_ATOMS3R
    kl::boot::post([] {
        static kl::MiniUi ui(backend);
        ui.create();
        mini = &ui;
        if (wifi_reset_pending)
            ui.reset_hold(); // held through the start-up
    });
#else
    kl::boot::post([] {
        static kl::PlotterUi ui(backend);
        ui.create();
    });
#endif
}

// The display and the start-up screen, first thing (the printer's screen
// comes later: start_screen)
static void
start_boot_screen()
{
#if CONFIG_PLOTTER_BOARD_ATOMS3R
    // The button drives the status screen; while the start-up screen is
    // up, a press closes it (once finished) and nothing else happens
    atoms3r::Button button;
    button.press = [] {
        if (kl::boot::visible()) {
            if (kl::boot::closable())
                kl::boot::close();
        } else if (mini) {
            mini->press();
        }
    };
    button.hold = [] { if (mini && !kl::boot::visible()) mini->hold(); };
    button.holding = [](float f) {
        if (mini && !kl::boot::visible())
            mini->holding(f);
    };
    // Keys to GND on G7 and G8: held 1 s while idle, print the file of
    // [gcode_macro _BUTTON] variable_g7_file / variable_g8_file
    for (int gpio : {7, 8}) {
        atoms3r::Key k;
        k.gpio = gpio;
        k.hold_ms = 1000;
        k.hold = [gpio] {
            if (mini && !kl::boot::visible())
                mini->key_hold("g" + std::to_string(gpio));
        };
        k.holding = [](float f) {
            if (mini && !kl::boot::visible())
                mini->key_holding(f);
        };
        button.keys.push_back(k);
    }
#if CONFIG_PLOTTER_NETWORK
    // Held while the board starts: reset the WiFi settings
    button.boot_holding = [](float f) {
        if (kl::boot::visible())
            kl::boot::reset_holding(f);
        if (mini)
            mini->reset_holding(f);
    };
    button.boot_hold = [] {
        if (kl::boot::visible())
            kl::boot::reset_holding(1.f);
        if (mini)
            mini->reset_hold();
        else
            wifi_reset_pending = true;
    };
    button.boot_hold_ms = kl::kWifiResetHoldMs;
#endif
    board::start_ui([] { kl::boot::create(); }, button);
#else
    board::start_ui([] { kl::boot::create(); });
#endif
}
#endif

/****************************************************************
 * G-code responses on the console
 ****************************************************************/

namespace console_out {

#if CONFIG_SPIRAM
static const size_t MAX_BYTES = 32 * 1024;
#else
static const size_t MAX_BYTES = 4 * 1024;
#endif

static std::mutex lock;
static std::deque<std::string> queue;
static size_t queued_bytes = 0, dropped = 0;
static TaskHandle_t task = nullptr;

static void
task_fn(void *)
{
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        for (;;) {
            std::string m;
            size_t lost = 0;
            {
                std::lock_guard<std::mutex> g(lock);
                if (queue.empty())
                    break;
                m = std::move(queue.front());
                queue.pop_front();
                queued_bytes -= m.size();
                lost = dropped;
                dropped = 0;
            }
            // The global stream: ConsoleMute (later) redirects it, and a
            // task's own stdout keeps what it was when the task started
            FILE *out = _GLOBAL_REENT->_stdout;
            if (lost)
                fprintf(out, "// (%u responses not shown on the console)\n",
                        (unsigned)lost);
            fprintf(out, "%s\n", m.c_str());
            fflush(out);
        }
    }
}

// Start the printing task (before the first push)
static void
start()
{
    xTaskCreatePinnedToCore(task_fn, "console", 4096, nullptr, 1, &task, 0);
}

// GCodeDispatch responder (klippy task): queue, never wait.  When the
// console cannot keep up, new responses are dropped (and counted).
static void
push(const std::string &m)
{
    {
        std::lock_guard<std::mutex> g(lock);
        if (queued_bytes + m.size() > MAX_BYTES) {
            dropped++;
            return;
        }
        queue.push_back(m);
        queued_bytes += m.size();
    }
    xTaskNotifyGive(task);
}

} // namespace console_out

/****************************************************************
 * Console sharing with the MCU link (simulated MCU)
 ****************************************************************/

// While muted, console text goes to a RAM ring buffer instead (the last
// LOG_RING_SIZE bytes), served as /server/files/klippy.log on CoreS3
#if CONFIG_SPIRAM
static const size_t LOG_RING_SIZE = 128 * 1024;
#else
static const size_t LOG_RING_SIZE = 4 * 1024;
#endif

struct LogRing {
    char *buf = nullptr;
    size_t pos = 0;     // next write offset
    bool wrapped = false;
    std::mutex lock;

    static int write_fn(void *cookie, const char *data, int len) {
        auto *r = (LogRing *)cookie;
        std::lock_guard<std::mutex> g(r->lock);
        for (int i = 0; i < len; i++) {
            r->buf[r->pos++] = data[i];
            if (r->pos == LOG_RING_SIZE) {
                r->pos = 0;
                r->wrapped = true;
            }
        }
        return len;
    }
    std::string text() {
        std::lock_guard<std::mutex> g(lock);
        if (!buf)
            return "";
        std::string out;
        if (wrapped)
            out.assign(buf + pos, LOG_RING_SIZE - pos);
        out.append(buf, pos);
        return out;
    }
};
static LogRing log_ring;

struct ConsoleMute {
    FILE *log_ = nullptr;
    explicit ConsoleMute(bool active) {
        if (!active)
            return;
        fflush(stdout);
        esp_log_level_set("*", ESP_LOG_WARN);
        log_ring.buf = (char *)heap_caps_malloc(LOG_RING_SIZE, MALLOC_CAP_SPIRAM)
                           ?: (char *)malloc(LOG_RING_SIZE);
        if (log_ring.buf)
            log_ = funopen(&log_ring, nullptr, LogRing::write_fn, nullptr,
                           nullptr);
        if (!log_) {
            esp_log_level_set("*", ESP_LOG_NONE);
            log_ = fopen("/dev/null", "w");
        }
        setvbuf(log_, nullptr, _IOLBF, 256);
        stdout = stderr = log_;
        _GLOBAL_REENT->_stdout = _GLOBAL_REENT->_stderr = log_;
    }
};

/****************************************************************
 * Klippy task
 ****************************************************************/

// A line of the start-up screen
#if PLOTTER_SCREEN
#define BOOT_STEP(name, text, st) kl::boot::step(name, text, kl::boot::st)
#else
#define BOOT_STEP(name, text, st) do {} while (0)
#endif

static void
klippy_task(void *)
{
#if PLOTTER_SCREEN
    start_boot_screen();
#endif
    BOOT_STEP("Storage", "mounting", PENDING);
    mem_report::stage("boot");
    bool have_storage = mount_storage();
    if (have_storage)
        BOOT_STEP("Storage", "ready", OK);
    else
        BOOT_STEP("Storage", "failed", FAIL);
    std::string gcode_dir = "/data/gcodes";
    std::string cfg = "";
    std::string config_dir = "/data/config";
#if CONFIG_PLOTTER_CYD
    printf("\nESP32Klipper plotter (CYD: screen + microSD)\n");
#endif
#if PLOTTER_SD
    BOOT_STEP("SD card", "reading", PENDING);
    bool sd = mount_sd();
    if (sd) {
        // G-code files in /gcodes or the card's root; printer.cfg in the
        // root replaces the internal one (and Mainsail edits that one)
        gcode_dir = is_dir("/sd/gcodes") ? "/sd/gcodes" : SD;
        cfg = read_text("/sd/printer.cfg");
        if (!cfg.empty()) {
            printf("printer.cfg: from the SD card\n");
            config_dir = SD;
        }
    }
    printf("G-code files: %s\n", gcode_dir.c_str());
    mem_report::stage("storage");
    if (sd)
        BOOT_STEP("SD card", config_dir == SD ? "printer.cfg, G-code"
                                              : "G-code", OK);
    else
        BOOT_STEP("SD card", "no card (internal storage)", WARN);
#endif
#if CONFIG_PLOTTER_NETWORK
    // Does not wait: the screen comes first (WiFi reset by holding it,
    // QR codes for the setup)
    BOOT_STEP("WiFi", "starting", PENDING);
    wifi::start();
    mem_report::stage("wifi");
#endif
    BOOT_STEP("printer.cfg", "loading", PENDING);

    std::string cfg_path = "/data/config/printer.cfg";
    if (cfg.empty() && have_storage)
        cfg = read_text(cfg_path);
    if (cfg.empty()) {
        cfg = sample_cfg;
        if (FILE *f = have_storage ? fopen(cfg_path.c_str(), "wb") : nullptr) {
            fwrite(cfg.data(), 1, cfg.size(), f);
            fclose(f);
            printf("printer.cfg: wrote the sample configuration\n");
        }
    }
    kl::PrinterOptions opt;
    // Moonraker serves the configuration (configfile object)
#if CONFIG_PLOTTER_NETWORK
    opt.keep_config = true;
#endif
#if CONFIG_SPIRAM
    // With PSRAM, Klipper's own buffering.  The CYD values (steps sent only
    // ~50 ms ahead) ran dry on the CoreS3 with WiFi traffic: "Timer too
    // close".  Live position (motion_report) reads the trapq history, so
    // keep it longer than the step generation lead.
    opt.buffer_time_high = 1.0;
    opt.queuing.bgflush_sg_low = 0.45;
    opt.queuing.bgflush_sg_high = 0.70;
    opt.queuing.history_expire = 2.0;
#endif
    static kl::Printer p(opt);
    // G-code responses on the console, printed by a low priority task:
    // printed by the klippy task, they stalled it (a 2.3 KB HELP took
    // ~0.23 s on the AtomS3R's USB console while plotting -> "Timer too
    // close")
    console_out::start();
    p.gcode().set_responder(console_out::push);
    // FIRMWARE_RESTART / RESTART G-code: restart from another task so the
    // command's reply still goes out
    p.set_restart_handler([] {
        xTaskCreate([](void *) { restart_board(); }, "restart", 3072,
                    nullptr, 5, nullptr);
    });
    // Not changed from Mainsail while printing (Moonraker::write_blocked)
    auto on_flash = [](const std::string &dir) {
        return dir.compare(0, 6, "/data/") == 0;
    };
    // [include] and SAVE_CONFIG: files next to the printer.cfg read above
    if (have_storage || config_dir != "/data/config") {
        auto store = std::make_shared<kl::PosixFileSystem>(config_dir);
        store->internal_flash = on_flash(config_dir);
        p.set_config_store(store);
    }
    std::string err;
#if CONFIG_SPIRAM
    // The configuration (macros, sections) is many small blocks, which
    // would all go to internal RAM (< SPIRAM_MALLOC_ALWAYSINTERNAL): a large
    // printer.cfg took ~70 KB of it and the MCU link thread could not start.
    // PSRAM first while it loads.
    heap_caps_malloc_extmem_enable(0);
#endif
    bool cfg_ok = p.load_config(cfg, &err);
#if CONFIG_SPIRAM
    heap_caps_malloc_extmem_enable(CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL);
#endif
    cfg.clear();
    cfg.shrink_to_fit();
    mem_report::stage("config");
    if (!cfg_ok) {
        printf("printer.cfg error: %s\n", err.c_str());
        BOOT_STEP("printer.cfg", err, FAIL);
    } else {
        BOOT_STEP("printer.cfg", "loaded", OK);
    }
    for (const auto &w : p.warnings())
        printf("warning: %s\n", w.c_str());

    std::string port = CONFIG_PLOTTER_MCU_PORT;
    if (port.empty())
        port = p.mcu_serial();
    bool shares_console = port == "usbjtag" || port.compare(0, 7, "uart:0:") == 0;

    auto gcodes = std::make_shared<kl::PosixFileSystem>(gcode_dir);
    gcodes->internal_flash = on_flash(gcode_dir);
    p.set_filesystem(gcodes);
#if CONFIG_PLOTTER_NETWORK
    auto config = std::make_shared<kl::PosixFileSystem>(config_dir);
    config->internal_flash = on_flash(config_dir);
    kl::Moonraker::Options mo;
    mo.hostname = CONFIG_PLOTTER_HOSTNAME;
    mo.cpu = CONFIG_IDF_TARGET;
    mo.memory_info = [](uint64_t *total, uint64_t *avail) {
        *total = heap_caps_get_total_size(MALLOC_CAP_8BIT);
        *avail = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    };
    mo.restart = restart_board;
    mo.www = std::make_shared<kl::PosixFileSystem>("/data/www");
    mo.www->internal_flash = true;
    static kl::Moonraker mr(p, gcodes, config, mo);
#endif
    // After the Moonraker listener exists, so the line is in its history
    p.gcode().respond_info(std::string("Last reset: ") + reset_reason_text());
#if CONFIG_PLOTTER_NETWORK
    kl::EspServerConfig sc;
    sc.www_dir = "/data/www";
    sc.hook = [](httpd_req_t *req, esp_err_t *ret) {
        if (wifi::http_hook(req, ret))
            return true;
        if (req->method != HTTP_GET
            || (strcmp(req->uri, "/server/files/klippy.log") != 0
                && strcmp(req->uri, "/server/files/logs/klippy.log") != 0))
            return false;
        std::string t = log_ring.text();
        httpd_resp_set_type(req, "text/plain");
        *ret = httpd_resp_send(req, t.data(), t.size());
        return true;
    };
    if (!kl::esp_server_start(mr, sc, &err))
        printf("HTTP server: %s\n", err.c_str());
    mem_report::stage("http");
#endif
#if PLOTTER_SCREEN
    start_screen(p, gcode_dir);
    vTaskDelay(pdMS_TO_TICKS(300)); // first screen drawn before the link
    mem_report::stage("screen");
#endif
#if CONFIG_PLOTTER_NETWORK
    // The address in the log before the console may be muted (sim MCU);
    // the start-up screen counts the seconds
    for (int i = 0; i < 20 && wifi::joining(); i++) {
        auto st = wifi::short_status();
        BOOT_STEP("WiFi", "connecting " + (st.size() > 1 ? st[1] : "")
                              + " (" + std::to_string(i) + " s)", PENDING);
        wifi::wait(1000);
    }
    {
        if (!wifi::ip().empty())
            BOOT_STEP("WiFi", wifi::ip(), OK);
        else if (wifi::ap_mode())
            BOOT_STEP("WiFi", "access point " + wifi::ap_name(), OK);
        else if (!wifi::host().empty())
            BOOT_STEP("WiFi", "setup access point " + wifi::ap_name(), WARN);
        else
            BOOT_STEP("WiFi", "not connected", WARN);
    }
    printf("\nESP32Klipper plotter: %s\n", wifi::status().c_str());
#endif
    printf("heap free %u (internal %u)\n",
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

    mem_report::stage("joined");

    if (cfg_ok) {
        if (shares_console) {
            printf("MCU on the console port (%s): console muted\n@@LINK_START@@\n",
                   port.c_str());
            vTaskDelay(pdMS_TO_TICKS(500));
        }
        static ConsoleMute mute(shares_console);
        BOOT_STEP("MCU", "connecting " + port, PENDING);
        if (p.connect(port, p.mcu_baud(), &err)) {
            BOOT_STEP("MCU", "connected", OK);
            mem_report::stage("mcu");
            mem_report::start(p);
            BOOT_STEP("Klippy", "starting", PENDING);
#if CONFIG_PLOTTER_SIM_HOMING
            kl::install_sim_homing(p);
#endif
        } else {
            printf("MCU connect failed: %s\n", err.c_str());
            BOOT_STEP("MCU", err, FAIL);
#if PLOTTER_SCREEN
            kl::boot::finish(true);
#endif
        }
    } else {
#if PLOTTER_SCREEN
        kl::boot::finish(true); // printer.cfg error shown
#endif
    }
#if PLOTTER_SCREEN
    // Klippy ready, or shut down while starting: the start-up screen ends
    int64_t boot_wait_until = esp_timer_get_time() + 30 * 1000000LL;
    bool boot_done = false;
#endif
    bool autostart = strlen(CONFIG_PLOTTER_AUTOSTART) > 0;
    for (;;) {
#if PLOTTER_SCREEN
        if (!boot_done) {
            if (p.is_ready()) {
                BOOT_STEP("Klippy", "ready", OK);
                kl::boot::finish(false);
                boot_done = true;
            } else if (esp_timer_get_time() > boot_wait_until) {
                std::string m = p.snapshot().state_message;
                BOOT_STEP("Klippy", m.substr(0, m.find('\n')), FAIL);
                kl::boot::finish(true);
                boot_done = true;
            }
        }
#endif
        if (autostart && p.is_ready()) {
            autostart = false;
            p.submit_script(std::string("G28 X Y\nSDCARD_PRINT_FILE FILENAME=")
                                + CONFIG_PLOTTER_AUTOSTART,
                            nullptr,
                            "Print started at boot (PLOTTER_AUTOSTART)");
        }
        p.poll();
        if (!p.is_ready())
            vTaskDelay(pdMS_TO_TICKS(10));
    }
}

extern "C" void
app_main(void)
{
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    xTaskCreatePinnedToCore(klippy_task, "klippy", KLIPPY_STACK, nullptr, 10,
                            nullptr, 1);
}
