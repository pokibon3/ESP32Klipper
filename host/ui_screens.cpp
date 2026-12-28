// Renders the local UI (components/ui) in a few printer states to PNG
// files, to check the layout without the board.
//
//   ./build/host/ui_screens build/ui_screens [480x320]
//
// Default size 320x240 (CYD, CoreS3); 480x320 is the JC3248W535; 128x128
// renders the AtomS3R status screen (MiniUi) instead.
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include <chrono>
#include <thread>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <zlib.h>

#include "chelper_api.h"
#include "lvgl.h"
#include "ui/boot_screen.hpp"
#include "ui/mini_ui.hpp"
#include "ui/plotter_ui.hpp"

namespace kl {
uint64_t now_us() { return (uint64_t)(get_monotonic() * 1e6); }
int64_t heap_free_bytes() { return -1; }
int64_t heap_min_free_bytes() { return -1; }
void heap_monitor_start() {}
int64_t heap_monitor_stop() { return -1; }
std::string task_report() { return ""; }
} // namespace kl

extern "C" uint32_t
lv_port_tick_ms(void)
{
    using namespace std::chrono;
    static const auto t0 = steady_clock::now();
    return (uint32_t)duration_cast<milliseconds>(steady_clock::now() - t0)
        .count();
}

namespace {

constexpr int MAX_W = 480, MAX_H = 320;
int W = 320, H = 240;
lv_color_t framebuf[MAX_W * MAX_H];
lv_color_t drawbuf[MAX_W * MAX_H];

void
flush_cb(lv_disp_drv_t *drv, const lv_area_t *a, lv_color_t *px)
{
    for (int y = a->y1; y <= a->y2; y++)
        for (int x = a->x1; x <= a->x2; x++)
            framebuf[y * W + x] = *px++;
    lv_disp_flush_ready(drv);
}

void
put32(std::vector<uint8_t> &v, uint32_t x)
{
    for (int i = 3; i >= 0; i--)
        v.push_back((uint8_t)(x >> (i * 8)));
}

void
chunk(FILE *f, const char *type, const std::vector<uint8_t> &data)
{
    std::vector<uint8_t> c;
    put32(c, (uint32_t)data.size());
    c.insert(c.end(), type, type + 4);
    c.insert(c.end(), data.begin(), data.end());
    uint32_t crc = crc32(0, c.data() + 4, (uInt)(c.size() - 4));
    put32(c, crc);
    fwrite(c.data(), 1, c.size(), f);
}

void
write_png(const std::string &path)
{
    std::vector<uint8_t> raw;
    for (int y = 0; y < H; y++) {
        raw.push_back(0);
        for (int x = 0; x < W; x++) {
            lv_color_t c = framebuf[y * W + x];
            uint32_t c32 = lv_color_to32(c);
            raw.push_back((c32 >> 16) & 0xff);
            raw.push_back((c32 >> 8) & 0xff);
            raw.push_back(c32 & 0xff);
        }
    }
    uLongf len = compressBound(raw.size());
    std::vector<uint8_t> z(len);
    compress(z.data(), &len, raw.data(), raw.size());
    z.resize(len);
    FILE *f = fopen(path.c_str(), "wb");
    if (!f) {
        perror(path.c_str());
        return;
    }
    static const uint8_t sig[] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
    fwrite(sig, 1, 8, f);
    std::vector<uint8_t> ihdr;
    put32(ihdr, W);
    put32(ihdr, H);
    ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});
    chunk(f, "IHDR", ihdr);
    chunk(f, "IDAT", z);
    chunk(f, "IEND", {});
    fclose(f);
    printf("wrote %s\n", path.c_str());
}

class FakeBackend : public kl::UiBackend {
public:
    kl::PrinterSnapshot s;
    std::vector<std::string> ran;
    kl::PrinterSnapshot snapshot() override { return s; }
    kl::FilesPlace place = kl::FilesPlace::SD_CARD;
    kl::FilesPlace files_place() override { return place; }
    std::vector<std::pair<std::string, size_t>> list_files() override {
        return {{"card_opt.gcode", 184320},
                {"flowers/rose_a4.gcode", 1572864},
                {"flowers/tulip.gcode", 402112},
                {"flowers/old/daisy.gcode", 96256},
                {"test_square.gcode", 812}};
    }
    void run_gcode(const std::string &script) override {
        ran.push_back(script);
    }
    std::vector<std::string> list_macros() override {
        return {"PEN_CHANGE", "_HELPER", "CANCEL_PRINT", "PARK", "PAUSE",
                "RESUME", "TEST_PATTERN"};
    }
    bool can_restart() override { return true; }
    // File menu (as on the remote with a microSD card)
    bool can_delete(const std::string &) override { return true; }
    std::string copy_label(const std::string &) override {
        return "To microSD";
    }
    std::string job;
    std::string file_job() override { return job; }
    std::string replaces(const std::string &, bool) override {
        return "card_opt.gcode on microSD";
    }
    std::vector<std::string> system_info() override {
        return {"Board: CYD (ESP32), screen + microSD",
                "G-code files: /sd/gcodes", "RAM free 61 KB (lowest 38 KB)",
                "Up 0:12:34"};
    }
    void changed() { s.seq++; }
    // WiFi (CoreS3)
    bool ap = false;
    bool wifi_supported() override { return true; }
    std::string wifi_status() override {
        return ap ? "AP ESP32Klipper-3D8C / pass k7mq2xht\n"
                    "Mainsail: http://192.168.4.1/"
                  : "Connected: home-network (192.168.1.217)";
    }
    bool wifi_scan_results(std::vector<kl::WifiNetwork> *out) override {
        *out = {{"home-network", -44, true}, {"home-network-5G", -58, true},
                {"cafe free wifi", -71, false}, {"neighbor", -83, true}};
        return true;
    }
    bool wifi_ap_mode() override { return ap; }
    std::vector<std::string> wifi_short_status() override {
        if (ap)
            return {"ESP32Klipper-3D8C", "pw k7mq2xht"};
        return {"192.168.1.217", "home-network"};
    }
    // QR code: 0 none, 1 setup step 1, 2 setup step 2, 3 joined
    int qr_stage = 0;
    bool wifi_qr(kl::WifiQr *q) override {
        *q = kl::WifiQr();
        switch (qr_stage) {
        case 1:
            q->setup = true;
            q->title = "1/2 Join WiFi";
            q->text = "WIFI:T:WPA;S:ESP32Klipper-3D8C;P:k7mq2xht;;";
            q->lines = {"Scan with the phone's camera", "ESP32Klipper-3D8C",
                        "Password: k7mq2xht"};
            return true;
        case 2:
            q->setup = true;
            q->title = "2/2 Setup page";
            q->text = "http://192.168.4.1/wifi";
            q->lines = {"Choose your WiFi on the page that opens (or scan "
                        "this code)",
                        q->text};
            return true;
        case 3:
            q->title = "Mainsail";
            q->text = "http://192.168.1.217/";
            q->lines = {q->text, "WiFi: home-network"};
            return true;
        }
        return false;
    }
};

void
render()
{
    // Let the theme's style transitions finish
    auto until = std::chrono::steady_clock::now()
                 + std::chrono::milliseconds(400);
    while (std::chrono::steady_clock::now() < until) {
        lv_timer_handler();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    lv_obj_invalidate(lv_scr_act());
    lv_refr_now(nullptr);
}

int
mini_screens(FakeBackend &be, const std::string &out)
{
    kl::PrinterSnapshot &s = be.s;
    kl::MiniUi ui(be);
    s.button_files = {{"g7", "card_opt.gcode"}, {"g8", "card_opt_mama.gcode"}};
    ui.create();
    be.changed();
    ui.update();
    render();
    write_png(out + "/m1_idle.png");

    ui.key_holding(0.6f); // the G8 key
    render();
    write_png(out + "/m2_holding.png");
    ui.key_holding(0.f);
    ui.press(); // idle: the status instead of the face
    render();
    write_png(out + "/m2b_idle_status.png");
    ui.press();

    s.homed_axes = "xyz";
    s.live_pos[0] = 123.4;
    s.live_pos[1] = 56.7;
    s.print.state = "printing";
    s.print.filename = "flowers/rose_a4.gcode";
    s.print.print_duration = 61.;
    s.progress = 0.42;
    be.changed();
    ui.update();
    render();
    write_png(out + "/m3_printing.png");

    ui.press();
    render();
    write_png(out + "/m4_pause_pressed.png");
    s.print.state = "paused";
    be.changed();
    ui.update();
    render();
    write_png(out + "/m5_paused.png");
    s.print.state = "printing";
    be.changed();
    ui.update();
    ui.hold();
    render();
    write_png(out + "/m5b_hold_stop.png");

    be.ap = true;
    s.print.state = "standby";
    s.print.filename = "";
    be.changed();
    ui.update();
    ui.update();
    render();
    write_png(out + "/m6_ap.png");

    s.ready = false;
    s.state_message = "Shutdown: Timer too close";
    s.print.state = "standby";
    be.changed();
    ui.update();
    ui.update();
    render();
    write_png(out + "/m7_shutdown.png");

    // Setup access point: QR codes; WiFi reset at start-up
    s.ready = true;
    s.state_message = "";
    be.qr_stage = 1;
    be.changed();
    ui.update();
    ui.update();
    render();
    write_png(out + "/m8_qr_join.png");
    be.qr_stage = 2;
    be.changed();
    ui.update();
    ui.update();
    render();
    write_png(out + "/m8b_qr_page.png");
    ui.reset_holding(0.5f);
    render();
    write_png(out + "/m9_reset_holding.png");
    ui.reset_hold();
    render();
    write_png(out + "/m9b_reset_done.png");
    for (auto &r : be.ran)
        printf("ran: %s\n", r.c_str());
    return 0;
}

} // namespace

int
main(int argc, char **argv)
{
    std::string out = argc > 1 ? argv[1] : "build/ui_screens";
    if (argc > 2 && (sscanf(argv[2], "%dx%d", &W, &H) != 2 || W > MAX_W
                     || H > MAX_H || W < 1 || H < 1)) {
        fprintf(stderr, "size: WxH, up to %dx%d\n", MAX_W, MAX_H);
        return 1;
    }
    lv_init();
    static lv_disp_draw_buf_t buf;
    lv_disp_draw_buf_init(&buf, drawbuf, nullptr, W * H);
    static lv_disp_drv_t drv;
    lv_disp_drv_init(&drv);
    drv.hor_res = W;
    drv.ver_res = H;
    drv.flush_cb = flush_cb;
    drv.draw_buf = &buf;
    lv_disp_drv_register(&drv);

    FakeBackend be;
    kl::PrinterSnapshot &s = be.s;
    s.ready = true;
    s.pen_pin = "LASER";
    s.axis_max[0] = 250.;
    s.axis_max[1] = 180.;
    // Start-up screen
    kl::boot::create();
    kl::boot::step("Storage", "ready", kl::boot::OK);
    if (W > 160)
        kl::boot::step("SD card", "printer.cfg, G-code", kl::boot::OK);
    kl::boot::step("WiFi", "192.168.1.220", kl::boot::OK);
    kl::boot::step("printer.cfg", "loaded", kl::boot::OK);
    kl::boot::step("MCU", "connecting uart:1:2:1", kl::boot::PENDING);
    for (int i = 0; i < 4; i++) // the splash's animations
        render();
    write_png(out + "/0_boot.png");
    kl::boot::step("MCU", "No response from MCU (uart:1:2:1)",
                   kl::boot::FAIL);
    kl::boot::finish(true);
    render();
    write_png(out + "/0b_boot_failed.png");
    kl::boot::close();
    if (W <= 160)
        return mini_screens(be, out);
    kl::PlotterUi ui(be);
    ui.create();

    // Idle after power-on
    be.changed();
    ui.update();
    render();
    write_png(out + "/1_status_idle.png");

    // Printing
    s.homed_axes = "xyz";
    s.live_pos[0] = 123.4;
    s.live_pos[1] = 56.7;
    s.pen_value = 1.;
    s.print.state = "printing";
    s.print.filename = "card_opt.gcode";
    s.print.print_duration = 61.;
    s.progress = 0.42;
    s.speed_factor = 120.;
    s.sd_active = true;
    be.changed();
    ui.update();
    render();
    write_png(out + "/2_status_printing.png");

    // Paused
    s.print.state = "paused";
    s.pen_value = 0.;
    be.changed();
    ui.update();
    render();
    write_png(out + "/3_status_paused.png");

    // Cancel confirmation
    ui.confirm_cancel();
    render();
    write_png(out + "/4_confirm_cancel.png");
    ui.close_dialog();

    ui.confirm_print("card_opt.gcode");
    render();
    write_png(out + "/4b_confirm_print.png");
    ui.close_dialog();

    // Files
    s.print.state = "complete";
    s.progress = 1.;
    s.print.print_duration = 131.6;
    be.changed();
    ui.update();
    ui.show_tab(kl::PlotterUi::TAB_STATUS);
    render();
    write_png(out + "/4c_status_complete.png");
    ui.show_tab(kl::PlotterUi::TAB_FILES);
    render();
    write_png(out + "/5_files.png");
    be.place = kl::FilesPlace::INTERNAL;
    ui.refresh_files();
    render();
    write_png(out + "/5g_files_internal.png");
    be.place = kl::FilesPlace::SD_CARD;
    ui.open_dir("flowers");
    render();
    write_png(out + "/5b_files_folder.png");
    ui.open_dir("");
    ui.file_menu("flowers/tulip.gcode");
    render();
    write_png(out + "/5c_file_menu.png");
    ui.close_dialog();
    ui.confirm_delete("card_opt.gcode");
    render();
    write_png(out + "/5d_confirm_delete.png");
    ui.close_dialog();
    ui.confirm_replace("card_opt.gcode", false);
    render();
    write_png(out + "/5f_confirm_replace.png");
    ui.close_dialog();
    be.job = "Copying card_opt.gcode 45%";
    ui.update();
    render();
    write_png(out + "/5e_files_job.png");
    be.job.clear();
    ui.update();

    // Move tab
    ui.show_tab(kl::PlotterUi::TAB_MOVE);
    render();
    write_png(out + "/6_move.png");

    // Macros, System
    ui.show_tab(kl::PlotterUi::TAB_MACROS);
    ui.refresh_macros();
    render();
    write_png(out + "/6b_macros.png");
    ui.show_tab(kl::PlotterUi::TAB_SYSTEM);
    ui.update();
    ui.update();
    render();
    write_png(out + "/6c_system.png");
    ui.confirm_estop();
    render();
    write_png(out + "/6d_confirm_estop.png");
    ui.close_dialog();
    // WiFi pages
    ui.show_wifi();
    ui.update();
    render();
    write_png(out + "/6e_wifi.png");
    be.ap = true;
    ui.update();
    render();
    write_png(out + "/6f_wifi_ap.png");
    ui.close_wifi();
    ui.show_tab(kl::PlotterUi::TAB_MOVE);

    // Error toast (jog before homing)
    s.homed_axes = "";
    s.last_error = "Must home axis first: 10.000 0.000 0.000 [0.000]";
    s.error_seq++;
    be.changed();
    ui.update();
    render();
    write_png(out + "/7_error.png");

    // Shutdown
    ui.show_tab(kl::PlotterUi::TAB_STATUS);
    s.ready = false;
    s.state_message = "Shutdown: Timer too close\nOnce the underlying issue"
                      " is corrected, use the FIRMWARE_RESTART command.";
    be.changed();
    ui.update();
    render();
    write_png(out + "/8_shutdown.png");

    // QR codes: setup access point (opens by itself), then joined
    s.ready = true;
    s.state_message = "";
    be.qr_stage = 1;
    be.changed();
    ui.update();
    render();
    write_png(out + "/9_qr_join.png");
    be.qr_stage = 2;
    ui.update();
    render();
    write_png(out + "/9b_qr_page.png");
    be.qr_stage = 3;
    ui.update();
    render();
    write_png(out + "/9c_qr_mainsail.png");
    ui.close_qr();
    ui.show_reset_hold(0.4f);
    render();
    write_png(out + "/9d_reset_holding.png");
    ui.show_reset_hold(1.f);
    render();
    write_png(out + "/9e_reset_done.png");
    return 0;
}
