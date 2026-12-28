// Local touch UI for the pen plotter (LVGL 8, 320x240 landscape).
//
// Five tabs (the parts of KlipperScreen a pen plotter uses): Status (state,
// file, progress, speed factor, pause/resume/cancel), Files (print a file
// from storage; copy or delete it where the backend can), Move (jog, home, pen, motors off), Macros (run a
// [gcode_macro]) and System (state, memory, emergency stop, restart).  The
// UI only reads PrinterSnapshot copies and submits G-code scripts, so it
// runs in its own task next to the klippy task.  All calls must come from
// the task that runs lv_timer_handler().
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "klippy/printer.hpp"

struct _lv_obj_t;
struct _lv_timer_t;

namespace kl {

struct WifiNetwork {
    std::string ssid;
    int rssi = 0;
    bool secure = false;
};

// QR code for the phone, by the WiFi state: the access point to join
// (WIFI:... code), then the setup page, or Mainsail's address
struct WifiQr {
    std::string text;               // QR code contents ("" = none)
    std::string title;              // one short line
    std::vector<std::string> lines; // what the code says, in words
    // The setup access point is open and no network joined: the screen
    // shows the code by itself
    bool setup = false;
};

// Where the files of list_files() are (shown on the Files tab)
enum class FilesPlace { UNKNOWN, INTERNAL, SD_CARD };

class UiBackend {
public:
    virtual ~UiBackend() = default;
    virtual PrinterSnapshot snapshot() = 0;
    virtual std::vector<std::pair<std::string, size_t>> list_files() = 0;
    // UNKNOWN: the Files tab does not say where the files are
    virtual FilesPlace files_place() { return FilesPlace::UNKNOWN; }
    // Queue a G-code script (runs in the klippy task)
    virtual void run_gcode(const std::string &script) = 0;
    // The same with a console note (who started a print)
    virtual void run_gcode(const std::string &script, const std::string &note) {
        (void)note;
        run_gcode(script);
    }
    // Print a file of list_files()
    virtual void start_print(const std::string &path) {
        run_gcode("SDCARD_PRINT_FILE FILENAME=" + path,
                  "Print started from the touch screen");
    }
    // Files tab menu (a tap on a file).  Delete: the file can be deleted
    // (the screen asks first).  Copy: copy_label() names where the copy
    // goes ("To microSD"), "" = no copy.  The work may take a while: the
    // backend says what it is doing in file_job() ("" = nothing), and
    // files_seq() increases when the list may have changed.
    virtual bool can_delete(const std::string &path) {
        (void)path;
        return false;
    }
    virtual void delete_file(const std::string &path) { (void)path; }
    virtual std::string copy_label(const std::string &path) {
        (void)path;
        return "";
    }
    virtual void copy_file(const std::string &path) { (void)path; }
    // The file the copy of path (print: or the print of path) would
    // replace, in words ("a.gcode on the plotter"), "" = none: the screen
    // asks first
    virtual std::string replaces(const std::string &path, bool print) {
        (void)path;
        (void)print;
        return "";
    }
    virtual std::string file_job() { return ""; }
    virtual uint32_t files_seq() { return 0; }
    // A message for the user (done, failed), once; "" = none
    virtual std::string take_notice() { return ""; }
    // [gcode_macro] names
    virtual std::vector<std::string> list_macros() { return {}; }
    // M112 at once (not queued behind other commands)
    virtual void emergency_stop() { run_gcode("M112"); }
    // FIRMWARE_RESTART: reset the MCU and restart the host
    virtual bool can_restart() { return false; }
    virtual void restart() {}
    // Extra lines for the System tab (network address, memory, ...)
    virtual std::vector<std::string> system_info() { return {}; }
    // WiFi setup (boards with WiFi): status text, network scan (start,
    // then poll the results until true), join a network (saved)
    virtual bool wifi_supported() { return false; }
    virtual std::string wifi_status() { return ""; }
    // Short form for small screens (up to two lines; default: wifi_status)
    virtual std::vector<std::string> wifi_short_status() {
        std::string st = wifi_status();
        size_t nl = st.find('\n');
        if (nl == std::string::npos)
            return {st};
        return {st.substr(0, nl), st.substr(nl + 1)};
    }
    virtual void wifi_scan_start() {}
    virtual bool wifi_scan_results(std::vector<WifiNetwork> *) { return true; }
    virtual void wifi_connect(const std::string &ssid,
                              const std::string &password) {}
    // Access point mode (the board is its own network; saved).  Without
    // one (wifi_has_ap false) the WiFi page has no AP mode or QR button.
    virtual bool wifi_has_ap() { return true; }
    virtual bool wifi_ap_mode() { return false; }
    virtual void wifi_set_ap_mode(bool on) {}
    // QR code to show (false: none)
    virtual bool wifi_qr(WifiQr *) { return false; }
    // Forget the saved network (and access point mode): the setup access
    // point opens
    virtual void wifi_forget() {}
};

// Hold to reset the WiFi settings: touching the screen (or holding the
// button) while the board starts, for this long
constexpr uint32_t kWifiResetHoldMs = 5000;

// Backend on a Printer in the same process
class PrinterUiBackend : public UiBackend {
public:
    explicit PrinterUiBackend(Printer &p) : p_(p) {}
    PrinterSnapshot snapshot() override { return p_.snapshot(); }
    std::vector<std::pair<std::string, size_t>> list_files() override;
    void run_gcode(const std::string &script) override {
        p_.submit_script(script);
    }
    void run_gcode(const std::string &script,
                   const std::string &note) override {
        p_.submit_script(script, nullptr, note);
    }
    FilesPlace files_place() override { return place; }
    std::vector<std::string> list_macros() override;
    void emergency_stop() override;
    bool can_restart() override { return (bool)restart_board; }
    // Resets the MCU (if its firmware can), then calls restart_board
    void restart() override;
    std::vector<std::string> system_info() override {
        return info ? info() : std::vector<std::string>();
    }

    // Board functions (set by the firmware)
    std::function<void()> restart_board;
    std::function<std::vector<std::string>()> info;
    FilesPlace place = FilesPlace::UNKNOWN;

protected:
    Printer &p_;
};

class PlotterUi {
public:
    enum Tab {
        TAB_STATUS = 0,
        TAB_FILES = 1,
        TAB_MOVE = 2,
        TAB_MACROS = 3,
        TAB_SYSTEM = 4
    };

    explicit PlotterUi(UiBackend &backend);
    ~PlotterUi();
    PlotterUi(const PlotterUi &) = delete;
    PlotterUi &operator=(const PlotterUi &) = delete;

    // Build the screen on the active display (starts a 200 ms update timer)
    void create();
    // Read the backend now (otherwise done by the timer)
    void update();
    void show_tab(Tab t);
    void refresh_files();
    // Files tab folder ("" = top; a tap on a folder opens it)
    void open_dir(const std::string &dir);
    void refresh_macros();
    // Dialogs (also used by the host screenshot tool)
    void confirm_print(const std::string &filename);
    // Files tab: what to do with a file (print, copy, delete)
    void file_menu(const std::string &path);
    void confirm_delete(const std::string &path);
    void confirm_replace(const std::string &path, bool print);
    void confirm_cancel();
    void confirm_estop();
    void confirm_restart();
    void close_dialog();
    // WiFi setup pages (System tab)
    void show_wifi();
    void show_wifi_password(const std::string &ssid);
    void close_wifi();
    // QR code page (opens by itself while the setup access point is open)
    void show_qr();
    void close_qr();
    // WiFi reset by holding the screen at start-up: the page while held
    // (also used by the host screenshot tool)
    void show_reset_hold(float fraction);

private:
    struct Widgets;
    UiBackend &backend_;
    Widgets *w_;
    _lv_timer_t *timer_ = nullptr;
    uint32_t last_seq_ = 0, last_error_seq_ = 0;
    bool first_update_ = true;
    std::vector<std::string> macros_;
    struct FileEntry {
        std::string name, path; // shown name, path from the top
        bool dir = false;
    };
    std::vector<FileEntry> files_;
    std::string cur_dir_; // "" or "a/b/"
    std::string pending_file_;
    std::string file_job_;     // backend's file_job(), shown on the Files tab
    uint32_t files_seq_ = 0;   // backend's files_seq() last seen
    std::string menu_copy_;    // the file menu's copy button
    void update_file_job();
    std::function<void()> dialog_action_;
    uint32_t ticks_ = 0;
    std::vector<WifiNetwork> wifi_nets_;
    bool wifi_scanning_ = false;
    std::string wifi_ssid_;
    double jog_step_ = 10.;
    PrinterSnapshot snap_;

    void build_header(_lv_obj_t *scr);
    void build_status(_lv_obj_t *tab);
    void build_files(_lv_obj_t *tab);
    void file_tapped(int index); // -1 = ".."
    void build_move(_lv_obj_t *tab);
    void build_macros(_lv_obj_t *tab);
    void build_system(_lv_obj_t *tab);
    void update_system();
    void confirm(const char *title, const char *text, const char *ok_label,
                 std::function<void()> action);
    void set_speed(double percent);
    void update_wifi();
    void fill_wifi_list();
    void update_qr();
    bool qr_setup_ = false; // last WifiQr::setup (opens the page on a rise)
    uint32_t reset_t0_ = 0; // start-up hold: when it was first seen
    int reset_state_ = 0;   // 0 none, 1 holding, 2 done (until released)
    _lv_timer_t *reset_timer_ = nullptr;
    void check_reset_hold();
    static void on_reset_timer(_lv_timer_t *t);
    void show_error(const std::string &msg);
    void show_notice(const std::string &msg); // the toast, not red
    void apply(const PrinterSnapshot &s);
    void jog(char axis, double dir);
    static void on_timer(_lv_timer_t *t);
};

} // namespace kl
