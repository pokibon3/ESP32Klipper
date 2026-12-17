// UiBackend on the plotter's Moonraker API: the touch screen of the
// plotter (kl::PlotterUi) on another board.
//
// One WebSocket to ws://<plotter>/websocket, as Mainsail uses: the status
// comes as printer.objects.subscribe updates, G-code errors as "!! "
// responses, and commands are JSON-RPC calls answered later (the screen
// never waits for a command).  The WebSocket task fills a PrinterSnapshot
// that the LVGL task copies.
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#pragma once

#include <condition_variable>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "ui/plotter_ui.hpp"

struct cJSON;

class RemoteBackend : public kl::UiBackend {
public:
    // board: shown on the System tab ("JC3248W535")
    explicit RemoteBackend(const char *board) : board_(board) {}

    // Starts the WebSocket task (it waits for WiFi)
    void start();

    kl::PrinterSnapshot snapshot() override;
    std::vector<std::pair<std::string, size_t>> list_files() override;
    void run_gcode(const std::string &script) override;
    std::vector<std::string> list_macros() override;
    void emergency_stop() override;
    bool can_restart() override { return connected_; }
    void restart() override;
    std::vector<std::string> system_info() override;

    bool wifi_supported() override { return true; }
    bool wifi_has_ap() override { return false; }
    std::string wifi_status() override;
    void wifi_scan_start() override;
    bool wifi_scan_results(std::vector<kl::WifiNetwork> *out) override;
    void wifi_connect(const std::string &ssid,
                      const std::string &password) override;
    void wifi_forget() override;

    // WebSocket client callbacks (its task)
    void on_open();
    void on_close();
    void on_text(const char *data, int len);

private:
    enum Kind { K_NONE, K_LIST, K_SUBSCRIBE, K_FILES, K_GCODE };
    struct Pending {
        Kind kind = K_NONE;
        bool done = false;
        cJSON *result = nullptr; // K_FILES: kept for the waiting caller
    };

    void task();
    static void task_entry(void *arg);
    std::string host();
    int call(const char *method, cJSON *params, Kind kind);
    void subscribe(const std::vector<std::string> &objects);
    void apply_status(const cJSON *status);
    void set_error(const std::string &msg);
    void set_offline(const std::string &msg);

    std::mutex lock_;
    std::condition_variable cv_;
    kl::PrinterSnapshot snap_;
    std::string pen_object_; // "output_pin pen" etc.
    std::vector<std::string> macros_;
    std::vector<std::pair<std::string, size_t>> files_;
    std::map<int, Pending> pending_;
    int next_id_ = 1;
    int gcode_running_ = 0; // G-code calls not answered yet
    bool connected_ = false;
    std::string url_;
    void *client_ = nullptr; // esp_websocket_client_handle_t
    const char *board_;
};
