// UiBackend on the plotter's Moonraker API: the touch screen of the
// plotter (kl::PlotterUi) on another board.
//
// One WebSocket to ws://<plotter>/websocket, as Mainsail uses: the status
// comes as printer.objects.subscribe updates, G-code errors as "!! "
// responses, and commands are JSON-RPC calls answered later (the screen
// never waits for a command).  The WebSocket task fills a PrinterSnapshot
// that the LVGL task copies.
//
// Files: the plotter's (print, delete) and, with set_local_files(), the
// ones on this board's card, listed as the folder "microSD": printed by an
// upload to the top of the plotter's files with print=true, copied there by
// the same upload without printing, deleted on the card.  A plotter file
// is copied to the top of the card by a download.  Either replaces a file
// of the same name (replaces() names it for the screen to ask first).  Uploads and downloads run in a
// task of their own, one at a time (file_job() says how far).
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

    // The card mounted at mount ("/sd"), listed as the folder label; call
    // before start()
    void set_local_files(const char *mount, const char *label);

    kl::PrinterSnapshot snapshot() override;
    std::vector<std::pair<std::string, size_t>> list_files() override;
    void start_print(const std::string &path) override;
    bool can_delete(const std::string &path) override;
    void delete_file(const std::string &path) override;
    std::string copy_label(const std::string &path) override;
    void copy_file(const std::string &path) override;
    std::string replaces(const std::string &path, bool print) override;
    std::string file_job() override;
    uint32_t files_seq() override;
    std::string take_notice() override;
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
    enum Kind { K_NONE, K_LIST, K_SUBSCRIBE, K_FILES, K_GCODE, K_DELETE };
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
    std::vector<std::pair<std::string, size_t>> plotter_files();

    // Card files (remote_files.cpp)
    bool local_path(const std::string &path, std::string *rel = nullptr);
    void list_local(const std::string &rel, int depth,
                    std::vector<std::pair<std::string, size_t>> *out);
    void notice(const std::string &msg);
    void files_changed();
    struct Job {
        bool upload = true;  // card -> plotter; false: plotter -> card
        bool print = false;  // upload: print it on arrival
        std::string path;    // card: relative to the mount; plotter: gcodes/
    };
    bool start_job(const Job &j);
    static void job_entry(void *arg);
    bool upload(const Job &j, std::string *err);
    bool download(const Job &j, std::string *err);
    void job_progress(const std::string &verb, const std::string &name,
                      size_t done, size_t total);
    std::string local_mount_, local_label_;
    Job job_;
    bool job_busy_ = false;
    std::string job_text_, notice_;
    uint32_t files_seq_ = 0;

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
