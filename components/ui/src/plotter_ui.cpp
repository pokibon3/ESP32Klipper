// Local touch UI (see plotter_ui.hpp).
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "ui/plotter_ui.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "lvgl.h"

namespace kl {

namespace {

constexpr uint32_t kUpdateMs = 500; // status refresh

const lv_font_t *const kFontSmall = &lv_font_montserrat_14;
const lv_font_t *const kFontMid = &lv_font_montserrat_20;
const lv_font_t *const kFontBig = &lv_font_montserrat_28;

// Sizes and positions for one screen size (chosen by create() from the
// display's resolution).  Positions are inside a tab (after its padding).
struct Layout {
    const lv_font_t *font;       // text (theme font)
    const lv_font_t *font_small; // header, secondary text
    const lv_font_t *font_title; // file name
    const lv_font_t *font_tabs;  // tab bar
    const lv_font_t *font_info;  // System tab lines
    int header_h, tabbar_h, pad;
    int btn_h;            // big buttons (Pause / Cancel, E-stop, ...)
    int btn_w2;           // two of them in a row
    int btn_w3;           // three of them in a row
    // Status tab
    int bar_y, bar_h, bar_right; // bar width = tab width - bar_right
    int percent_y;
    int times_y, times_y_idle; // with / without a job
    int msg_y, msg_y_shutdown;
    int speed_y, speed_h, speed_btn_w;
    // Files tab
    int list_y, small_btn_w, small_btn_h;
    // Move tab
    int jog, col_w, step_h, step_y, pen_y, motors_y;
    // WiFi pages, dialogs
    int page_btn_h, close_w, scan_w, ap_w, cancel_w;
    int wifi_status_y, wifi_list_y, pw_y, pw_h, kb_top;
    int dialog_w, dialog_btn_h;
};

// 320x240 (CYD, CoreS3)
const Layout kSmall = {
    kFontSmall, kFontSmall, kFontMid, kFontSmall, kFontSmall,
    28, 40, 6,
    44, 146, 96,
    38, 16, 92,
    30,
    64, 34,
    86, 34,
    84, 30, 56,
    34, 44, 28,
    160, 136, 38, 18, 66, 112,
    32, 48, 80, 92, 84,
    38, 78, 36, 38, 80,
    280, 48,
};

// 480x320 (JC3248W535): larger text and touch targets
const Layout kLarge = {
    kFontMid, kFontSmall, kFontBig, kFontMid, kFontSmall,
    34, 60, 8,
    54, 220, 146,
    46, 22, 110,
    38,
    80, 44,
    112, 44,
    108, 42, 84,
    48, 64, 40,
    210, 236, 48, 26, 86, 146,
    44, 64, 110, 136, 110,
    54, 104, 54, 48, 110,
    380, 56,
};

const Layout *L = &kSmall;

void
set_text(lv_obj_t *label, const char *text)
{
    const char *old = lv_label_get_text(label);
    if (!old || strcmp(old, text) != 0)
        lv_label_set_text(label, text);
}

// Width of a sample text: labels that change often start at fixed columns
// sized for their widest value, so they do not shift as numbers change
int
text_w(const lv_font_t *font, const char *text)
{
    lv_point_t sz;
    lv_txt_get_size(&sz, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return sz.x;
}

lv_obj_t *
column_label(lv_obj_t *parent, const lv_font_t *font, int x)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, x, 0);
    lv_label_set_text(l, "");
    return l;
}

// The setters below touch the object only on a change: LVGL redraws (and
// may re-layout) on every style/flag/state call, and drawing competes with
// klippy for the flash cache shared by both cores
void
set_enabled(lv_obj_t *obj, bool en)
{
    if (en == !lv_obj_has_state(obj, LV_STATE_DISABLED))
        return;
    if (en)
        lv_obj_clear_state(obj, LV_STATE_DISABLED);
    else
        lv_obj_add_state(obj, LV_STATE_DISABLED);
}

void
set_visible(lv_obj_t *obj, bool v)
{
    if (v == !lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN))
        return;
    if (v)
        lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

std::string
fmt_duration(double secs)
{
    if (secs < 0.)
        secs = 0.;
    long t = (long)(secs + .5);
    char buf[32];
    if (t >= 3600)
        snprintf(buf, sizeof(buf), "%ld:%02ld:%02ld", t / 3600, t / 60 % 60,
                 t % 60);
    else
        snprintf(buf, sizeof(buf), "%ld:%02ld", t / 60, t % 60);
    return buf;
}

std::string
fmt_size(size_t n)
{
    char buf[32];
    if (n >= 1024 * 1024)
        snprintf(buf, sizeof(buf), "%.1f MB", n / 1048576.);
    else if (n >= 1024)
        snprintf(buf, sizeof(buf), "%.1f KB", n / 1024.);
    else
        snprintf(buf, sizeof(buf), "%u B", (unsigned)n);
    return buf;
}

lv_obj_t *
make_button(lv_obj_t *parent, const char *text, lv_color_t color, int w,
            int h)
{
    lv_obj_t *b = lv_btn_create(parent);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_bg_color(b, color, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x33383d), LV_STATE_DISABLED);
    lv_obj_set_style_text_color(b, lv_color_hex(0x80868b), LV_STATE_DISABLED);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    return b;
}

void
set_button_text(lv_obj_t *btn, const char *text)
{
    set_text(lv_obj_get_child(btn, 0), text);
}

lv_obj_t *
plain_container(lv_obj_t *parent)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_remove_style_all(c);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    return c;
}

// Jog pad (btnmatrix) layout; hidden buttons keep the grid square
// ("" ends a map, so the hidden corner buttons are " ")
const char *const kJogMap[] = {" ",  "Y+",           " ",  "\n",
                               "X-", LV_SYMBOL_HOME, "X+", "\n",
                               " ",  "Y-",           " ",  ""};
enum { JOG_YP = 1, JOG_XM = 3, JOG_HOME = 4, JOG_XP = 5, JOG_YM = 7 };
const char *const kStepMap[] = {"1", "10", "50", ""};
const double kSteps[] = {1., 10., 50.};

} // namespace

struct PlotterUi::Widgets {
    lv_obj_t *tabview = nullptr;
    // header
    lv_obj_t *state_dot = nullptr, *state = nullptr;
    lv_obj_t *pos_x = nullptr, *pos_y = nullptr, *pen = nullptr;
    // status tab
    lv_obj_t *file = nullptr, *bar = nullptr, *percent = nullptr;
    lv_obj_t *times = nullptr, *left = nullptr, *message = nullptr;
    int left_x = 0; // column of "Left ~"
    lv_obj_t *btn_pause = nullptr, *btn_cancel = nullptr;
    lv_obj_t *speed_row = nullptr, *speed = nullptr, *velocity = nullptr;
    // files tab
    lv_obj_t *file_count = nullptr, *file_list = nullptr;
    // move tab
    lv_obj_t *jog = nullptr, *steps = nullptr;
    lv_obj_t *btn_pen_up = nullptr, *btn_pen_down = nullptr;
    lv_obj_t *btn_motors_off = nullptr, *pen_state = nullptr;
    // macros tab
    lv_obj_t *macro_list = nullptr, *macro_empty = nullptr;
    int macros_on = -1; // buttons enabled (-1 = not set yet)
    // system tab
    lv_obj_t *sys_info = nullptr, *btn_estop = nullptr, *btn_restart = nullptr;
    lv_obj_t *btn_wifi = nullptr;
    // WiFi pages (on the top layer while open)
    lv_obj_t *wifi_page = nullptr, *wifi_status = nullptr, *wifi_list = nullptr;
    lv_obj_t *wifi_ap_btn = nullptr;
    int wifi_ap_shown = -1; // AP mode shown on wifi_ap_btn
    lv_obj_t *pw_page = nullptr, *pw_text = nullptr;
    // QR code page
    lv_obj_t *qr_page = nullptr, *qr_code = nullptr, *qr_title = nullptr;
    lv_obj_t *qr_lines = nullptr;
    std::string qr_text; // in qr_code
    // WiFi reset (screen held at start-up)
    lv_obj_t *reset_page = nullptr, *reset_label = nullptr;
    lv_obj_t *reset_bar = nullptr;
    // error toast
    lv_obj_t *toast = nullptr, *toast_label = nullptr;
    lv_timer_t *toast_timer = nullptr;
    lv_obj_t *dialog = nullptr;
};

std::vector<std::pair<std::string, size_t>>
PrinterUiBackend::list_files()
{
    auto fs = p_.filesystem();
    if (!fs)
        return {};
    return fs->list();
}

std::vector<std::string>
PrinterUiBackend::list_macros()
{
    std::vector<std::string> out;
    p_.run_on_klippy([&] {
        for (const auto &n : p_.object_names())
            if (n.compare(0, 12, "gcode_macro ") == 0)
                out.push_back(n.substr(12));
    });
    return out;
}

void
PrinterUiBackend::emergency_stop()
{
    // Like Moonraker's printer.emergency_stop: not queued behind a running
    // command
    p_.run_on_klippy([this] {
        std::string e;
        p_.run_script("M112", &e);
    });
}

void
PrinterUiBackend::restart()
{
    p_.run_on_klippy([this] { p_.reset_mcu(); });
    if (restart_board)
        restart_board();
}

PlotterUi::PlotterUi(UiBackend &backend)
    : backend_(backend), w_(new Widgets)
{
}

PlotterUi::~PlotterUi()
{
    if (timer_)
        lv_timer_del(timer_);
    if (w_->toast_timer)
        lv_timer_del(w_->toast_timer);
    if (reset_timer_)
        lv_timer_del(reset_timer_);
    delete w_;
}

void
PlotterUi::create()
{
    lv_disp_t *disp = lv_disp_get_default();
    L = lv_disp_get_hor_res(disp) >= 480 && lv_disp_get_ver_res(disp) >= 320
            ? &kLarge
            : &kSmall;
    if (L->font != LV_FONT_DEFAULT) {
        // Same theme as the default one, with the bigger text font
        lv_theme_t *th = lv_theme_default_init(
            disp, lv_palette_main(LV_PALETTE_BLUE),
            lv_palette_main(LV_PALETTE_RED), LV_THEME_DEFAULT_DARK, L->font);
        lv_disp_set_theme(disp, th);
        // The screen and layers exist already (made with the old font)
        lv_obj_set_style_text_font(lv_scr_act(), L->font, 0);
        lv_obj_set_style_text_font(lv_layer_top(), L->font, 0);
        lv_obj_set_style_text_font(lv_layer_sys(), L->font, 0);
    }
    lv_obj_t *scr = lv_scr_act();
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    build_header(scr);

    lv_obj_t *tv = lv_tabview_create(scr, LV_DIR_BOTTOM, L->tabbar_h);
    w_->tabview = tv;
    lv_obj_set_size(tv, LV_HOR_RES, LV_VER_RES - L->header_h);
    lv_obj_set_pos(tv, 0, L->header_h);
    // Tabs change by the tab bar only (no swiping while jogging)
    lv_obj_clear_flag(lv_tabview_get_content(tv), LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *t_status = lv_tabview_add_tab(tv, LV_SYMBOL_HOME "\nStatus");
    lv_obj_t *t_files = lv_tabview_add_tab(tv, LV_SYMBOL_DIRECTORY "\nFiles");
    lv_obj_t *t_move = lv_tabview_add_tab(tv, LV_SYMBOL_GPS "\nMove");
    lv_obj_t *t_macros = lv_tabview_add_tab(tv, LV_SYMBOL_LIST "\nMacros");
    lv_obj_t *t_system = lv_tabview_add_tab(tv, LV_SYMBOL_SETTINGS "\nSystem");
    for (lv_obj_t *t : {t_status, t_files, t_move, t_macros, t_system}) {
        lv_obj_set_style_pad_all(t, L->pad, 0);
        lv_obj_clear_flag(t, LV_OBJ_FLAG_SCROLLABLE);
    }
    lv_obj_t *btns = lv_tabview_get_tab_btns(tv);
    lv_obj_set_style_text_font(btns, L->font_tabs, 0);
    lv_obj_add_event_cb(
        tv,
        [](lv_event_t *e) {
            auto *self = (PlotterUi *)lv_event_get_user_data(e);
            switch (lv_tabview_get_tab_act(self->w_->tabview)) {
            case TAB_FILES: self->refresh_files(); break;
            case TAB_MACROS: self->refresh_macros(); break;
            case TAB_SYSTEM: self->update_system(); break;
            default: break;
            }
        },
        LV_EVENT_VALUE_CHANGED, this);
    build_status(t_status);
    build_files(t_files);
    build_move(t_move);
    build_macros(t_macros);
    build_system(t_system);

    // Error toast over everything (tap to close)
    lv_obj_t *toast = lv_obj_create(lv_layer_top());
    w_->toast = toast;
    lv_obj_set_width(toast, LV_HOR_RES - 16);
    lv_obj_set_height(toast, LV_SIZE_CONTENT);
    lv_obj_align(toast, LV_ALIGN_BOTTOM_MID, 0, -L->tabbar_h - 6);
    lv_obj_set_style_bg_color(toast, lv_palette_darken(LV_PALETTE_RED, 2), 0);
    lv_obj_set_style_border_width(toast, 0, 0);
    lv_obj_set_style_pad_all(toast, 8, 0);
    lv_obj_add_flag(toast, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(toast, LV_OBJ_FLAG_SCROLLABLE);
    w_->toast_label = lv_label_create(toast);
    lv_obj_set_width(w_->toast_label, lv_pct(100));
    lv_label_set_long_mode(w_->toast_label, LV_LABEL_LONG_WRAP);
    lv_obj_add_event_cb(
        toast, [](lv_event_t *e) { lv_obj_add_flag(lv_event_get_target(e),
                                                   LV_OBJ_FLAG_HIDDEN); },
        LV_EVENT_CLICKED, nullptr);
    set_visible(toast, false);

    timer_ = lv_timer_create(on_timer, kUpdateMs, this);
    update();

    // Screen touched while the board starts: hold to reset the WiFi
    // settings.  The page is there before LVGL first reads the touch, so
    // the touch lands on it (no button below is pressed).
    lv_indev_t *in = lv_indev_get_next(nullptr);
    if (backend_.wifi_supported() && in
        && in->driver->type == LV_INDEV_TYPE_POINTER && in->driver->read_cb) {
        lv_indev_data_t d = {};
        in->driver->read_cb(in->driver, &d);
        if (d.state == LV_INDEV_STATE_PR) {
            reset_state_ = 1;
            reset_t0_ = lv_tick_get();
            show_reset_hold(0.f);
            reset_timer_ = lv_timer_create(on_reset_timer, 100, this);
        }
    }
}

void
PlotterUi::build_header(lv_obj_t *scr)
{
    lv_obj_t *h = plain_container(scr);
    lv_obj_set_size(h, LV_HOR_RES, L->header_h);
    lv_obj_set_style_bg_color(h, lv_color_hex(0x202428), 0);
    lv_obj_set_style_bg_opa(h, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(h, 8, 0);

    w_->state_dot = lv_obj_create(h);
    lv_obj_remove_style_all(w_->state_dot);
    lv_obj_set_size(w_->state_dot, 10, 10);
    lv_obj_set_style_radius(w_->state_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(w_->state_dot, LV_OPA_COVER, 0);
    lv_obj_align(w_->state_dot, LV_ALIGN_LEFT_MID, 0, 0);

    w_->state = lv_label_create(h);
    lv_obj_set_style_text_font(w_->state, L->font, 0);
    lv_obj_align(w_->state, LV_ALIGN_LEFT_MID, 16, 0);
    lv_label_set_text(w_->state, "");

    // Position and pen at fixed columns from the right edge
    int gap = text_w(L->font, "  ");
    int pen_x = LV_HOR_RES - 16 - text_w(L->font, "Pen down");
    int y_x = pen_x - gap - text_w(L->font, "Y -000.0");
    int x_x = y_x - gap - text_w(L->font, "X -000.0");
    w_->pos_x = column_label(h, L->font, x_x);
    w_->pos_y = column_label(h, L->font, y_x);
    w_->pen = column_label(h, L->font, pen_x);
}

void
PlotterUi::build_status(lv_obj_t *tab)
{
    w_->file = lv_label_create(tab);
    lv_obj_set_width(w_->file, lv_pct(100));
    lv_label_set_long_mode(w_->file, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(w_->file, L->font_title, 0);
    lv_obj_align(w_->file, LV_ALIGN_TOP_LEFT, 0, 0);

    w_->bar = lv_bar_create(tab);
    lv_obj_set_size(w_->bar, LV_HOR_RES - 2 * L->pad - L->bar_right, L->bar_h);
    lv_bar_set_range(w_->bar, 0, 1000);
    lv_obj_align(w_->bar, LV_ALIGN_TOP_LEFT, 0, L->bar_y);

    w_->percent = lv_label_create(tab);
    lv_obj_set_style_text_font(w_->percent, kFontBig, 0);
    lv_obj_align(w_->percent, LV_ALIGN_TOP_RIGHT, 0, L->percent_y);
    lv_label_set_text(w_->percent, "");

    w_->times = lv_label_create(tab);
    lv_obj_set_style_text_color(w_->times, lv_palette_lighten(LV_PALETTE_GREY, 2),
                                0);
    lv_obj_align(w_->times, LV_ALIGN_TOP_LEFT, 0, L->times_y);
    lv_label_set_text(w_->times, "");
    // "Left ~" at a fixed column after the longest "Time"
    w_->left = lv_label_create(tab);
    lv_obj_set_style_text_color(w_->left, lv_palette_lighten(LV_PALETTE_GREY, 2),
                                0);
    w_->left_x = text_w(L->font, "Time 00:00:00   ");
    lv_obj_align(w_->left, LV_ALIGN_TOP_LEFT, w_->left_x, L->times_y);
    lv_label_set_text(w_->left, "");

    w_->message = lv_label_create(tab);
    lv_obj_set_width(w_->message, lv_pct(100));
    lv_label_set_long_mode(w_->message, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(w_->message, lv_palette_main(LV_PALETTE_RED), 0);
    lv_obj_align(w_->message, LV_ALIGN_TOP_LEFT, 0, L->msg_y);
    lv_label_set_text(w_->message, "");

    // Speed factor (M220) while printing: KlipperScreen's "fine tune"
    lv_obj_t *row = plain_container(tab);
    w_->speed_row = row;
    lv_obj_set_size(row, lv_pct(100), L->speed_h);
    lv_obj_align(row, LV_ALIGN_TOP_LEFT, 0, L->speed_y);
    w_->speed = column_label(row, L->font, 0);
    // The toolhead's speed now (motion_report live_velocity)
    w_->velocity = column_label(row, L->font, text_w(L->font, "Speed 000%   "));
    lv_obj_t *slower = make_button(row, LV_SYMBOL_MINUS,
                                   lv_palette_main(LV_PALETTE_BLUE_GREY),
                                   L->speed_btn_w, L->speed_h);
    lv_obj_align(slower, LV_ALIGN_RIGHT_MID, -L->speed_btn_w - 6, 0);
    lv_obj_add_event_cb(
        slower,
        [](lv_event_t *e) {
            auto *self = (PlotterUi *)lv_event_get_user_data(e);
            self->set_speed(self->snap_.speed_factor - 50.);
        },
        LV_EVENT_CLICKED, this);
    lv_obj_t *faster = make_button(row, LV_SYMBOL_PLUS,
                                   lv_palette_main(LV_PALETTE_BLUE_GREY),
                                   L->speed_btn_w, L->speed_h);
    lv_obj_align(faster, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_event_cb(
        faster,
        [](lv_event_t *e) {
            auto *self = (PlotterUi *)lv_event_get_user_data(e);
            self->set_speed(self->snap_.speed_factor + 50.);
        },
        LV_EVENT_CLICKED, this);
    set_visible(row, false);

    w_->btn_pause = make_button(tab, LV_SYMBOL_PAUSE " Pause",
                                lv_palette_main(LV_PALETTE_AMBER), L->btn_w2,
                                L->btn_h);
    lv_obj_align(w_->btn_pause, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_add_event_cb(
        w_->btn_pause,
        [](lv_event_t *e) {
            auto *self = (PlotterUi *)lv_event_get_user_data(e);
            const std::string &ps = self->snap_.print.state;
            if (ps == "paused")
                self->backend_.run_gcode("RESUME");
            else if (ps == "printing")
                self->backend_.run_gcode("PAUSE");
            else if (!self->snap_.print.filename.empty())
                self->confirm_print(self->snap_.print.filename); // Reprint
        },
        LV_EVENT_CLICKED, this);

    w_->btn_cancel = make_button(tab, LV_SYMBOL_STOP " Cancel",
                                 lv_palette_main(LV_PALETTE_RED), L->btn_w2,
                                 L->btn_h);
    lv_obj_align(w_->btn_cancel, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_add_event_cb(
        w_->btn_cancel,
        [](lv_event_t *e) {
            ((PlotterUi *)lv_event_get_user_data(e))->confirm_cancel();
        },
        LV_EVENT_CLICKED, this);
}

void
PlotterUi::build_files(lv_obj_t *tab)
{
    w_->file_count = lv_label_create(tab);
    lv_obj_set_width(w_->file_count,
                     LV_HOR_RES - 2 * L->pad - L->small_btn_w - 8);
    lv_label_set_long_mode(w_->file_count, LV_LABEL_LONG_DOT);
    lv_obj_align(w_->file_count, LV_ALIGN_TOP_LEFT, 0,
                 (L->small_btn_h - lv_font_get_line_height(L->font)) / 2);
    lv_label_set_text(w_->file_count, "");

    lv_obj_t *refresh = make_button(tab, LV_SYMBOL_REFRESH,
                                    lv_palette_main(LV_PALETTE_BLUE),
                                    L->small_btn_w, L->small_btn_h);
    lv_obj_align(refresh, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_add_event_cb(
        refresh,
        [](lv_event_t *e) {
            ((PlotterUi *)lv_event_get_user_data(e))->refresh_files();
        },
        LV_EVENT_CLICKED, this);

    w_->file_list = lv_list_create(tab);
    lv_obj_set_size(w_->file_list, lv_pct(100),
                    LV_VER_RES - L->header_h - L->tabbar_h - 2 * L->pad
                        - L->list_y);
    lv_obj_align(w_->file_list, LV_ALIGN_TOP_LEFT, 0, L->list_y);
    lv_obj_set_style_pad_all(w_->file_list, 0, 0);
}

void
PlotterUi::refresh_files()
{
    // The backend lists every file with its path; show the current
    // folder's files and its subfolders (folders first)
    auto list = backend_.list_files();
    std::vector<FileEntry> dirs, files;
    std::vector<size_t> sizes;
    for (auto &f : list) {
        const std::string &p = f.first;
        if (p.compare(0, cur_dir_.size(), cur_dir_) != 0)
            continue;
        std::string rest = p.substr(cur_dir_.size());
        size_t slash = rest.find('/');
        if (slash == std::string::npos) {
            files.push_back({rest, p, false});
            sizes.push_back(f.second);
            continue;
        }
        std::string d = rest.substr(0, slash);
        bool seen = false;
        for (auto &e : dirs)
            seen = seen || e.name == d;
        if (!seen)
            dirs.push_back({d, cur_dir_ + d + "/", true});
    }
    std::sort(dirs.begin(), dirs.end(),
              [](const FileEntry &a, const FileEntry &b) {
                  return a.name < b.name;
              });
    files_ = dirs;
    files_.insert(files_.end(), files.begin(), files.end());

    lv_obj_clean(w_->file_list);
    auto add = [this](const char *icon, const std::string &text, int index) {
        lv_obj_t *b = lv_list_add_btn(w_->file_list, icon, text.c_str());
        lv_obj_t *lbl = lv_obj_get_child(b, 1);
        if (lbl)
            lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
        lv_obj_set_user_data(b, (void *)(intptr_t)index);
        lv_obj_add_event_cb(
            b,
            [](lv_event_t *e) {
                auto *self = (PlotterUi *)lv_event_get_user_data(e);
                int i = (int)(intptr_t)lv_obj_get_user_data(
                    lv_event_get_current_target(e));
                self->file_tapped(i);
            },
            LV_EVENT_CLICKED, this);
    };
    if (!cur_dir_.empty())
        add(LV_SYMBOL_UP, "..", -1);
    for (size_t i = 0; i < files_.size(); i++) {
        const FileEntry &f = files_[i];
        if (f.dir)
            add(LV_SYMBOL_DIRECTORY, f.name, (int)i);
        else
            add(LV_SYMBOL_FILE,
                f.name + "  (" + fmt_size(sizes[i - dirs.size()]) + ")",
                (int)i);
    }
    char buf[48];
    snprintf(buf, sizeof(buf), "%u file%s", (unsigned)files.size(),
             files.size() == 1 ? "" : "s");
    std::string title = buf;
    if (!cur_dir_.empty())
        title = "/" + cur_dir_.substr(0, cur_dir_.size() - 1) + "  " + title;
    FilesPlace place = backend_.files_place();
    if (place == FilesPlace::SD_CARD)
        title = LV_SYMBOL_SD_CARD " SD card  " + title;
    else if (place == FilesPlace::INTERNAL)
        title = LV_SYMBOL_DRIVE " Internal  " + title;
    set_text(w_->file_count, file_job_.empty() ? title.c_str()
                                                : file_job_.c_str());
}

void
PlotterUi::file_tapped(int i)
{
    if (i < 0) { // ".."
        size_t p = cur_dir_.rfind('/', cur_dir_.size() - 2);
        open_dir(p == std::string::npos ? "" : cur_dir_.substr(0, p + 1));
        return;
    }
    if (i >= (int)files_.size())
        return;
    if (!files_[i].dir) {
        file_menu(files_[i].path);
        return;
    }
    open_dir(files_[i].path);
}

void
PlotterUi::open_dir(const std::string &dir)
{
    cur_dir_ = dir;
    if (!cur_dir_.empty() && cur_dir_.back() != '/')
        cur_dir_ += '/';
    refresh_files();
    lv_obj_scroll_to_y(w_->file_list, 0, LV_ANIM_OFF);
}

void
PlotterUi::build_move(lv_obj_t *tab)
{
    // Jog pad
    lv_obj_t *jog = lv_btnmatrix_create(tab);
    w_->jog = jog;
    lv_btnmatrix_set_map(jog, (const char **)kJogMap);
    lv_obj_set_size(jog, L->jog, L->jog);
    lv_obj_align(jog, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_pad_all(jog, 2, 0);
    lv_obj_set_style_pad_gap(jog, 4, 0);
    for (int id : {0, 2, 6, 8})
        lv_btnmatrix_set_btn_ctrl(jog, id, LV_BTNMATRIX_CTRL_HIDDEN);
    lv_obj_set_style_text_color(jog, lv_color_hex(0x80868b),
                                LV_PART_ITEMS | LV_STATE_DISABLED);
    lv_obj_add_event_cb(
        jog,
        [](lv_event_t *e) {
            auto *self = (PlotterUi *)lv_event_get_user_data(e);
            uint16_t id = lv_btnmatrix_get_selected_btn(self->w_->jog);
            switch (id) {
            case JOG_YP: self->jog('Y', 1.); break;
            case JOG_YM: self->jog('Y', -1.); break;
            case JOG_XP: self->jog('X', 1.); break;
            case JOG_XM: self->jog('X', -1.); break;
            case JOG_HOME: self->backend_.run_gcode("G28"); break;
            default: break;
            }
        },
        LV_EVENT_VALUE_CHANGED, this);

    // Right column: step, pen, motors
    lv_obj_t *col = plain_container(tab);
    lv_obj_set_size(col, L->col_w, L->jog);
    lv_obj_align(col, LV_ALIGN_RIGHT_MID, 0, 0);

    lv_obj_t *step_label = lv_label_create(col);
    lv_label_set_text(step_label, "Step (mm)");
    lv_obj_align(step_label, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t *steps = lv_btnmatrix_create(col);
    w_->steps = steps;
    lv_btnmatrix_set_map(steps, (const char **)kStepMap);
    lv_btnmatrix_set_btn_ctrl_all(steps, LV_BTNMATRIX_CTRL_CHECKABLE);
    lv_btnmatrix_set_one_checked(steps, true);
    lv_btnmatrix_set_btn_ctrl(steps, 1, LV_BTNMATRIX_CTRL_CHECKED);
    lv_obj_set_size(steps, L->col_w, L->step_h);
    lv_obj_set_style_pad_all(steps, 2, 0);
    lv_obj_set_style_pad_gap(steps, 4, 0);
    lv_obj_align(steps, LV_ALIGN_TOP_LEFT, 0, L->step_y);
    lv_obj_add_event_cb(
        steps,
        [](lv_event_t *e) {
            auto *self = (PlotterUi *)lv_event_get_user_data(e);
            uint16_t id = lv_btnmatrix_get_selected_btn(self->w_->steps);
            if (id < 3)
                self->jog_step_ = kSteps[id];
        },
        LV_EVENT_VALUE_CHANGED, this);

    int pen_w = (L->col_w - 4) / 2;
    w_->btn_pen_up = make_button(col, "Pen up", lv_palette_main(LV_PALETTE_BLUE),
                                 pen_w, L->step_h);
    lv_obj_align(w_->btn_pen_up, LV_ALIGN_TOP_LEFT, 0, L->pen_y);
    lv_obj_add_event_cb(
        w_->btn_pen_up,
        [](lv_event_t *e) {
            auto *self = (PlotterUi *)lv_event_get_user_data(e);
            if (!self->snap_.pen_pin.empty())
                self->backend_.run_gcode("SET_PIN PIN=" + self->snap_.pen_pin
                                         + " VALUE=0");
        },
        LV_EVENT_CLICKED, this);
    w_->btn_pen_down = make_button(col, "Pen down",
                                   lv_palette_main(LV_PALETTE_BLUE), pen_w,
                                   L->step_h);
    lv_obj_align(w_->btn_pen_down, LV_ALIGN_TOP_RIGHT, 0, L->pen_y);
    lv_obj_add_event_cb(
        w_->btn_pen_down,
        [](lv_event_t *e) {
            auto *self = (PlotterUi *)lv_event_get_user_data(e);
            if (!self->snap_.pen_pin.empty())
                self->backend_.run_gcode("SET_PIN PIN=" + self->snap_.pen_pin
                                         + " VALUE=1");
        },
        LV_EVENT_CLICKED, this);

    w_->btn_motors_off = make_button(col, LV_SYMBOL_POWER " Motors off",
                                     lv_palette_main(LV_PALETTE_GREY), L->col_w,
                                     L->step_h);
    lv_obj_align(w_->btn_motors_off, LV_ALIGN_TOP_LEFT, 0, L->motors_y);
    lv_obj_add_event_cb(
        w_->btn_motors_off,
        [](lv_event_t *e) {
            ((PlotterUi *)lv_event_get_user_data(e))->backend_.run_gcode("M84");
        },
        LV_EVENT_CLICKED, this);
}

void
PlotterUi::set_speed(double percent)
{
    // 50 % steps from the current value, 50..300 %
    percent = std::round(percent / 50.) * 50.;
    percent = percent < 50. ? 50. : percent > 300. ? 300. : percent;
    char buf[32];
    snprintf(buf, sizeof(buf), "M220 S%d", (int)percent);
    backend_.run_gcode(buf);
}

namespace {
bool
hidden_macro(const std::string &name)
{
    // KlipperScreen hides "_" macros; PAUSE / RESUME / CANCEL_PRINT have
    // their own buttons in the Status tab
    if (name.empty() || name[0] == '_')
        return true;
    std::string u;
    for (char c : name)
        u += (char)toupper((unsigned char)c);
    return u == "PAUSE" || u == "RESUME" || u == "CANCEL_PRINT";
}
} // namespace

void
PlotterUi::build_macros(lv_obj_t *tab)
{
    w_->macro_list = lv_list_create(tab);
    lv_obj_set_size(w_->macro_list, lv_pct(100), lv_pct(100));
    lv_obj_set_style_pad_all(w_->macro_list, 0, 0);
    w_->macro_empty = lv_label_create(tab);
    lv_obj_set_width(w_->macro_empty, lv_pct(100));
    lv_label_set_long_mode(w_->macro_empty, LV_LABEL_LONG_WRAP);
    lv_label_set_text(w_->macro_empty,
                      "No macros: add [gcode_macro NAME] sections to"
                      " printer.cfg.");
    lv_obj_align(w_->macro_empty, LV_ALIGN_TOP_LEFT, 0, 4);
    set_visible(w_->macro_empty, false);
}

void
PlotterUi::refresh_macros()
{
    std::vector<std::string> names;
    for (auto &n : backend_.list_macros())
        if (!hidden_macro(n))
            names.push_back(n);
    if (names == macros_ && w_->macros_on >= 0)
        return;
    macros_ = std::move(names);
    lv_obj_clean(w_->macro_list);
    for (size_t i = 0; i < macros_.size(); i++) {
        lv_obj_t *b = lv_list_add_btn(w_->macro_list, LV_SYMBOL_PLAY,
                                      macros_[i].c_str());
        lv_obj_set_style_bg_color(b, lv_color_hex(0x33383d), LV_STATE_DISABLED);
        lv_obj_set_style_text_color(b, lv_color_hex(0x80868b),
                                    LV_STATE_DISABLED);
        lv_obj_set_user_data(b, (void *)(intptr_t)i);
        lv_obj_add_event_cb(
            b,
            [](lv_event_t *e) {
                auto *self = (PlotterUi *)lv_event_get_user_data(e);
                size_t i = (size_t)(intptr_t)lv_obj_get_user_data(
                    lv_event_get_current_target(e));
                if (i < self->macros_.size())
                    self->backend_.run_gcode(self->macros_[i]);
            },
            LV_EVENT_CLICKED, this);
    }
    set_visible(w_->macro_empty, macros_.empty());
    w_->macros_on = -1; // set the button states again
    apply(snap_);
}

void
PlotterUi::build_system(lv_obj_t *tab)
{
    w_->sys_info = lv_label_create(tab);
    lv_obj_set_style_text_font(w_->sys_info, L->font_info, 0);
    lv_obj_set_width(w_->sys_info, lv_pct(100));
    lv_label_set_long_mode(w_->sys_info, LV_LABEL_LONG_WRAP);
    lv_obj_align(w_->sys_info, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_label_set_text(w_->sys_info, "");

    // Two buttons, or three with WiFi setup
    bool wifi = backend_.wifi_supported();
    int bw = wifi ? L->btn_w3 : L->btn_w2;
    w_->btn_estop = make_button(tab, LV_SYMBOL_WARNING " E-stop",
                                lv_palette_main(LV_PALETTE_RED), bw, L->btn_h);
    lv_obj_align(w_->btn_estop, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_add_event_cb(
        w_->btn_estop,
        [](lv_event_t *e) {
            ((PlotterUi *)lv_event_get_user_data(e))->confirm_estop();
        },
        LV_EVENT_CLICKED, this);
    if (wifi) {
        w_->btn_wifi = make_button(tab, LV_SYMBOL_WIFI " WiFi",
                                   lv_palette_main(LV_PALETTE_TEAL), bw, L->btn_h);
        lv_obj_align(w_->btn_wifi, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_add_event_cb(
            w_->btn_wifi,
            [](lv_event_t *e) {
                ((PlotterUi *)lv_event_get_user_data(e))->show_wifi();
            },
            LV_EVENT_CLICKED, this);
    }
    w_->btn_restart = make_button(tab, LV_SYMBOL_REFRESH " Restart",
                                  lv_palette_main(LV_PALETTE_BLUE), bw, L->btn_h);
    lv_obj_align(w_->btn_restart, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_add_event_cb(
        w_->btn_restart,
        [](lv_event_t *e) {
            ((PlotterUi *)lv_event_get_user_data(e))->confirm_restart();
        },
        LV_EVENT_CLICKED, this);
}

void
PlotterUi::update_system()
{
    const PrinterSnapshot &s = snap_;
    std::string text = "Klippy: ";
    if (s.ready)
        text += "ready";
    else {
        std::string m = s.state_message;
        size_t nl = m.find('\n');
        text += m.substr(0, nl);
    }
    if (!s.pen_pin.empty())
        text += "\nPen: " + s.pen_pin;
    for (const auto &l : backend_.system_info())
        text += "\n" + l;
    set_text(w_->sys_info, text.c_str());
}

/****************************************************************
 * WiFi setup pages
 ****************************************************************/

namespace {
lv_obj_t *
make_page()
{
    lv_obj_t *pg = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(pg);
    lv_obj_set_size(pg, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_style_bg_color(pg, lv_color_hex(0x1d2125), 0);
    lv_obj_set_style_bg_opa(pg, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(pg, L->pad, 0);
    lv_obj_add_flag(pg, LV_OBJ_FLAG_CLICKABLE); // block the screen below
    lv_obj_clear_flag(pg, LV_OBJ_FLAG_SCROLLABLE);
    return pg;
}

const char *
signal_bars(int rssi)
{
    return rssi > -55 ? "****" : rssi > -67 ? "***" : rssi > -78 ? "**" : "*";
}
} // namespace

void
PlotterUi::show_wifi()
{
    if (w_->wifi_page)
        return;
    lv_obj_t *pg = make_page();
    w_->wifi_page = pg;
    lv_obj_t *title = lv_label_create(pg);
    lv_obj_set_style_text_font(title, kFontMid, 0);
    lv_label_set_text(title, LV_SYMBOL_WIFI); // buttons fill the row
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 0, 4);
    lv_obj_t *close = make_button(pg, LV_SYMBOL_CLOSE,
                                  lv_palette_main(LV_PALETTE_GREY),
                                  L->close_w, L->page_btn_h);
    lv_obj_align(close, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_add_event_cb(
        close,
        [](lv_event_t *e) {
            ((PlotterUi *)lv_event_get_user_data(e))->close_wifi();
        },
        LV_EVENT_CLICKED, this);
    lv_obj_t *scan = make_button(pg, LV_SYMBOL_REFRESH " Scan",
                                 lv_palette_main(LV_PALETTE_BLUE), L->scan_w,
                                 L->page_btn_h);
    lv_obj_align(scan, LV_ALIGN_TOP_RIGHT, -L->close_w - 6, 0);
    // Access point mode on / off
    w_->wifi_ap_btn = make_button(pg, "AP mode",
                                  lv_palette_main(LV_PALETTE_TEAL), L->ap_w,
                                  L->page_btn_h);
    lv_obj_align(w_->wifi_ap_btn, LV_ALIGN_TOP_RIGHT,
                 -L->close_w - L->scan_w - 12, 0);
    // QR code for the phone
    lv_obj_t *qr = make_button(pg, "QR", lv_palette_main(LV_PALETTE_INDIGO),
                               L->close_w, L->page_btn_h);
    lv_obj_align(qr, LV_ALIGN_TOP_RIGHT,
                 -L->close_w - L->scan_w - L->ap_w - 18, 0);
    lv_obj_add_event_cb(
        qr,
        [](lv_event_t *e) {
            ((PlotterUi *)lv_event_get_user_data(e))->show_qr();
        },
        LV_EVENT_CLICKED, this);
    w_->wifi_ap_shown = -1;
    lv_obj_add_event_cb(
        w_->wifi_ap_btn,
        [](lv_event_t *e) {
            auto *self = (PlotterUi *)lv_event_get_user_data(e);
            if (self->backend_.wifi_ap_mode()) {
                self->confirm("Join WiFi?",
                              "Leave access point mode and join the saved "
                              "network.",
                              "Join", [self] {
                                  self->backend_.wifi_set_ap_mode(false);
                              });
            } else {
                self->confirm("Access point mode?",
                              "This board becomes its own WiFi network. "
                              "Mainsail: http://192.168.4.1/",
                              "AP mode", [self] {
                                  self->backend_.wifi_set_ap_mode(true);
                              });
            }
        },
        LV_EVENT_CLICKED, this);
    if (!backend_.wifi_has_ap()) {
        // No access point of its own (the remote): only Scan and Close
        lv_obj_del(qr);
        lv_obj_del(w_->wifi_ap_btn);
        w_->wifi_ap_btn = nullptr;
    }
    lv_obj_add_event_cb(
        scan,
        [](lv_event_t *e) {
            auto *self = (PlotterUi *)lv_event_get_user_data(e);
            self->wifi_scanning_ = true;
            self->backend_.wifi_scan_start();
            self->fill_wifi_list();
        },
        LV_EVENT_CLICKED, this);
    w_->wifi_status = lv_label_create(pg);
    lv_obj_set_width(w_->wifi_status, lv_pct(100));
    lv_label_set_long_mode(w_->wifi_status, LV_LABEL_LONG_WRAP);
    lv_obj_align(w_->wifi_status, LV_ALIGN_TOP_LEFT, 0, L->wifi_status_y);
    lv_label_set_text(w_->wifi_status, "");
    w_->wifi_list = lv_list_create(pg);
    lv_obj_set_size(w_->wifi_list, lv_pct(100),
                    LV_VER_RES - 2 * L->pad - L->wifi_list_y);
    lv_obj_align(w_->wifi_list, LV_ALIGN_TOP_LEFT, 0, L->wifi_list_y);
    lv_obj_set_style_pad_all(w_->wifi_list, 0, 0);
    // Scan right away
    wifi_scanning_ = true;
    backend_.wifi_scan_start();
    fill_wifi_list();
    update_wifi();
}

void
PlotterUi::fill_wifi_list()
{
    lv_obj_clean(w_->wifi_list);
    if (wifi_scanning_) {
        lv_list_add_text(w_->wifi_list, "Scanning...");
        return;
    }
    if (wifi_nets_.empty())
        lv_list_add_text(w_->wifi_list, "No networks found");
    for (size_t i = 0; i < wifi_nets_.size(); i++) {
        const WifiNetwork &n = wifi_nets_[i];
        std::string text = n.ssid + "  " + signal_bars(n.rssi);
        lv_obj_t *b = lv_list_add_btn(
            w_->wifi_list, n.secure ? LV_SYMBOL_EYE_CLOSE : LV_SYMBOL_WIFI,
            text.c_str());
        lv_obj_t *lbl = lv_obj_get_child(b, 1);
        if (lbl)
            lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
        lv_obj_set_user_data(b, (void *)(intptr_t)i);
        lv_obj_add_event_cb(
            b,
            [](lv_event_t *e) {
                auto *self = (PlotterUi *)lv_event_get_user_data(e);
                size_t i = (size_t)(intptr_t)lv_obj_get_user_data(
                    lv_event_get_current_target(e));
                if (i >= self->wifi_nets_.size())
                    return;
                WifiNetwork n = self->wifi_nets_[i];
                if (n.secure) {
                    self->show_wifi_password(n.ssid);
                } else {
                    self->wifi_ssid_ = n.ssid;
                    self->confirm("Join network?", n.ssid.c_str(), "Join",
                                  [self] {
                                      self->backend_.wifi_connect(
                                          self->wifi_ssid_, "");
                                  });
                }
            },
            LV_EVENT_CLICKED, this);
    }
    // Last: forget the saved network
    lv_obj_t *f = lv_list_add_btn(w_->wifi_list, LV_SYMBOL_TRASH,
                                  "Forget saved WiFi");
    lv_obj_set_style_text_color(f, lv_palette_lighten(LV_PALETTE_RED, 2), 0);
    lv_obj_add_event_cb(
        f,
        [](lv_event_t *e) {
            auto *self = (PlotterUi *)lv_event_get_user_data(e);
            self->confirm("Forget WiFi?",
                          "Erase the saved network. The board opens its "
                          "setup access point (QR code on the screen).",
                          "Forget", [self] { self->backend_.wifi_forget(); });
        },
        LV_EVENT_CLICKED, this);
}

void
PlotterUi::update_wifi()
{
    set_text(w_->wifi_status, backend_.wifi_status().c_str());
    int ap = backend_.wifi_ap_mode() ? 1 : 0;
    if (w_->wifi_ap_btn && ap != w_->wifi_ap_shown) {
        w_->wifi_ap_shown = ap;
        set_button_text(w_->wifi_ap_btn, ap ? "Use WiFi" : "AP mode");
    }
    if (wifi_scanning_ && backend_.wifi_scan_results(&wifi_nets_)) {
        wifi_scanning_ = false;
        fill_wifi_list();
    }
}

void
PlotterUi::show_wifi_password(const std::string &ssid)
{
    if (w_->pw_page)
        return;
    wifi_ssid_ = ssid;
    lv_obj_t *pg = make_page();
    w_->pw_page = pg;
    lv_obj_t *title = lv_label_create(pg);
    lv_obj_set_width(title, LV_HOR_RES - 2 * L->pad - L->cancel_w - 6);
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    lv_label_set_text(title, ("Password: " + ssid).c_str());
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 0,
                 (L->page_btn_h - lv_font_get_line_height(L->font)) / 2);
    lv_obj_t *cancel = make_button(pg, "Cancel",
                                   lv_palette_main(LV_PALETTE_GREY),
                                   L->cancel_w, L->page_btn_h);
    lv_obj_align(cancel, LV_ALIGN_TOP_RIGHT, 0, 0);
    auto close_pw = [](lv_event_t *e) {
        auto *self = (PlotterUi *)lv_event_get_user_data(e);
        if (self->w_->pw_page) {
            lv_obj_del_async(self->w_->pw_page);
            self->w_->pw_page = nullptr;
        }
    };
    lv_obj_add_event_cb(cancel, close_pw, LV_EVENT_CLICKED, this);
    lv_obj_t *ta = lv_textarea_create(pg);
    w_->pw_text = ta;
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_password_mode(ta, true);
    lv_textarea_set_max_length(ta, 64);
    lv_textarea_set_placeholder_text(ta, "Password");
    lv_obj_set_size(ta, LV_HOR_RES - 2 * L->pad, L->pw_h);
    lv_obj_align(ta, LV_ALIGN_TOP_LEFT, 0, L->pw_y);
    lv_obj_add_state(ta, LV_STATE_FOCUSED); // show the cursor
    lv_obj_t *kb = lv_keyboard_create(pg);
    lv_obj_set_size(kb, LV_HOR_RES, LV_VER_RES - L->kb_top);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, L->pad);
    lv_keyboard_set_textarea(kb, ta);
    // Keyboard check mark: join; keyboard key: cancel
    lv_obj_add_event_cb(
        kb,
        [](lv_event_t *e) {
            auto *self = (PlotterUi *)lv_event_get_user_data(e);
            std::string pw = lv_textarea_get_text(self->w_->pw_text);
            self->backend_.wifi_connect(self->wifi_ssid_, pw);
            lv_obj_del_async(self->w_->pw_page);
            self->w_->pw_page = nullptr;
        },
        LV_EVENT_READY, this);
    lv_obj_add_event_cb(kb, close_pw, LV_EVENT_CANCEL, this);
}

void
PlotterUi::close_wifi()
{
    if (w_->pw_page) {
        lv_obj_del(w_->pw_page);
        w_->pw_page = nullptr;
    }
    if (w_->wifi_page) {
        lv_obj_del(w_->wifi_page);
        w_->wifi_page = nullptr;
        w_->wifi_ap_btn = nullptr;
    }
    wifi_scanning_ = false;
}

/****************************************************************
 * QR code page, WiFi reset at start-up
 ****************************************************************/

void
PlotterUi::show_qr()
{
    if (w_->qr_page)
        return;
    lv_obj_t *pg = make_page();
    w_->qr_page = pg;
    // QR code on the left (white, with its quiet zone), text on the right
    int qs = LV_VER_RES * 3 / 5;
    lv_obj_t *box = plain_container(pg);
    lv_obj_set_size(box, qs + 12, qs + 12);
    lv_obj_set_style_bg_color(box, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(box, 6, 0);
    lv_obj_align(box, LV_ALIGN_LEFT_MID, 0, 0);
    w_->qr_code = lv_qrcode_create(box, qs, lv_color_black(), lv_color_white());
    lv_obj_center(w_->qr_code);
    w_->qr_text.clear();
    lv_obj_t *close = make_button(pg, LV_SYMBOL_CLOSE,
                                  lv_palette_main(LV_PALETTE_GREY),
                                  L->close_w, L->page_btn_h);
    lv_obj_align(close, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_add_event_cb(
        close,
        [](lv_event_t *e) {
            ((PlotterUi *)lv_event_get_user_data(e))->close_qr();
        },
        LV_EVENT_CLICKED, this);
    int x = qs + 12 + 8;
    int tw = LV_HOR_RES - 2 * L->pad - x;
    w_->qr_title = lv_label_create(pg);
    lv_obj_set_style_text_font(w_->qr_title, L->font_title, 0);
    lv_obj_set_width(w_->qr_title, tw);
    lv_label_set_long_mode(w_->qr_title, LV_LABEL_LONG_WRAP);
    lv_obj_set_pos(w_->qr_title, x, L->page_btn_h + 6);
    lv_label_set_text(w_->qr_title, "");
    w_->qr_lines = lv_label_create(pg);
    lv_obj_set_style_text_font(w_->qr_lines, L->font_small, 0);
    lv_obj_set_width(w_->qr_lines, tw);
    lv_label_set_long_mode(w_->qr_lines, LV_LABEL_LONG_WRAP);
    lv_obj_align_to(w_->qr_lines, w_->qr_title, LV_ALIGN_OUT_BOTTOM_LEFT, 0,
                    6);
    lv_label_set_text(w_->qr_lines, "");
    update_qr();
}

void
PlotterUi::close_qr()
{
    if (w_->qr_page) {
        lv_obj_del_async(w_->qr_page);
        w_->qr_page = nullptr;
        w_->qr_code = nullptr;
    }
}

void
PlotterUi::update_qr()
{
    WifiQr q;
    if (!backend_.wifi_qr(&q))
        q = WifiQr();
    // Setup access point just opened (no network): show the code, unless
    // a job runs (the page would cover Pause) or the screen is held
    if (reset_state_ == 0) {
        const std::string &ps = snap_.print.state;
        if (q.setup && !qr_setup_ && ps != "printing" && ps != "paused")
            show_qr();
        qr_setup_ = q.setup;
    }
    if (!w_->qr_page)
        return;
    if (q.text != w_->qr_text) {
        w_->qr_text = q.text;
        if (q.text.empty())
            lv_canvas_fill_bg(w_->qr_code, lv_color_white(), LV_OPA_COVER);
        else
            lv_qrcode_update(w_->qr_code, q.text.data(), q.text.size());
    }
    set_text(w_->qr_title, q.title.c_str());
    std::string t;
    for (const auto &l : q.lines)
        t += (t.empty() ? "" : "\n") + l;
    set_text(w_->qr_lines, t.c_str());
    lv_obj_align_to(w_->qr_lines, w_->qr_title, LV_ALIGN_OUT_BOTTOM_LEFT, 0,
                    6);
}

void
PlotterUi::show_reset_hold(float fraction)
{
    if (!w_->reset_page) {
        lv_obj_t *pg = make_page();
        w_->reset_page = pg;
        lv_obj_t *title = lv_label_create(pg);
        lv_obj_set_style_text_font(title, L->font_title, 0);
        lv_label_set_text(title, LV_SYMBOL_WIFI "  Reset WiFi");
        lv_obj_align(title, LV_ALIGN_TOP_MID, 0, L->pad);
        w_->reset_label = lv_label_create(pg);
        lv_obj_set_width(w_->reset_label, lv_pct(90));
        lv_label_set_long_mode(w_->reset_label, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_align(w_->reset_label, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(w_->reset_label, LV_ALIGN_CENTER, 0, -L->btn_h / 2);
        w_->reset_bar = lv_bar_create(pg);
        lv_obj_set_size(w_->reset_bar, lv_pct(80), L->speed_h / 2);
        lv_obj_align(w_->reset_bar, LV_ALIGN_BOTTOM_MID, 0, -L->btn_h);
        lv_bar_set_range(w_->reset_bar, 0, 100);
    }
    bool done = fraction >= 1.f;
    set_text(w_->reset_label,
             done ? "WiFi settings erased.\nLet go of the screen."
                  : "Keep touching the screen to erase the saved WiFi "
                    "network.\nLet go to cancel.");
    lv_bar_set_value(w_->reset_bar, done ? 100 : (int32_t)(fraction * 100.f),
                     LV_ANIM_OFF);
    lv_obj_set_style_bg_color(w_->reset_bar,
                              lv_palette_main(done ? LV_PALETTE_GREEN
                                                   : LV_PALETTE_RED),
                              LV_PART_INDICATOR);
}

void
PlotterUi::on_reset_timer(lv_timer_t *t)
{
    ((PlotterUi *)t->user_data)->check_reset_hold();
}

void
PlotterUi::check_reset_hold()
{
    lv_indev_t *in = lv_indev_get_next(nullptr);
    bool held = in && in->proc.state == LV_INDEV_STATE_PR;
    if (held && reset_state_ == 1) {
        float f = (float)(lv_tick_get() - reset_t0_) / kWifiResetHoldMs;
        if (f >= 1.f) {
            backend_.wifi_forget();
            reset_state_ = 2;
        }
        show_reset_hold(f);
        return;
    }
    if (held)
        return; // erased: wait for the finger to go
    // Let go (before the time: nothing changes)
    if (w_->reset_page) {
        lv_obj_del_async(w_->reset_page);
        w_->reset_page = nullptr;
    }
    reset_state_ = 0;
    lv_timer_del(reset_timer_);
    reset_timer_ = nullptr;
}

void
PlotterUi::jog(char axis, double dir)
{
    char buf[96];
    snprintf(buf, sizeof(buf), "G91\nG1 %c%.3f F6000\nG90", axis,
             dir * jog_step_);
    backend_.run_gcode(buf);
}

void
PlotterUi::show_tab(Tab t)
{
    lv_tabview_set_act(w_->tabview, t, LV_ANIM_OFF);
    if (t == TAB_FILES)
        refresh_files();
}

namespace {
// Buttons of the open dialog (LVGL keeps the pointer; one dialog at a time)
const char *dialog_btns[] = {"OK", "Close", ""};

// Bigger buttons than the theme default (touch)
void
style_dialog(lv_obj_t *m)
{
    lv_obj_set_width(m, L->dialog_w);
    lv_obj_t *btns = lv_msgbox_get_btns(m);
    lv_obj_set_size(btns, lv_pct(100), L->dialog_btn_h);
    lv_obj_set_style_pad_gap(btns, 12, 0);
    lv_obj_set_style_pad_all(btns, 4, 0);
    lv_obj_set_style_bg_opa(btns, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(btns, lv_palette_main(LV_PALETTE_BLUE),
                              LV_PART_ITEMS);
    lv_obj_set_style_radius(btns, 6, LV_PART_ITEMS);
    lv_obj_center(m);
}
} // namespace

void
PlotterUi::confirm(const char *title, const char *text, const char *ok_label,
                   std::function<void()> action)
{
    if (w_->dialog)
        return;
    dialog_btns[0] = ok_label;
    dialog_action_ = std::move(action);
    lv_obj_t *m = lv_msgbox_create(nullptr, title, text,
                                   (const char **)dialog_btns, false);
    w_->dialog = m;
    style_dialog(m);
    lv_obj_add_event_cb(
        m,
        [](lv_event_t *e) {
            auto *self = (PlotterUi *)lv_event_get_user_data(e);
            lv_obj_t *mb = lv_event_get_current_target(e);
            bool go = lv_msgbox_get_active_btn(mb) == 0;
            lv_msgbox_close(mb);
            self->w_->dialog = nullptr;
            auto action = std::move(self->dialog_action_);
            self->dialog_action_ = nullptr;
            if (go && action)
                action();
        },
        LV_EVENT_VALUE_CHANGED, this);
}

// File menu buttons (LVGL keeps the map; one dialog at a time)
const char *menu_btns[8];

void
PlotterUi::file_menu(const std::string &path)
{
    std::string copy = backend_.copy_label(path);
    // Not the file being printed (deleting it under the print)
    const auto &ps = snap_.print;
    bool busy = ps.filename == path
                && (ps.state == "printing" || ps.state == "paused");
    bool del = backend_.can_delete(path) && !busy;
    if (copy.empty() && !del) {
        confirm_print(path);
        return;
    }
    if (w_->dialog)
        return;
    pending_file_ = path;
    menu_copy_ = copy;
    int n = 0;
    menu_btns[n++] = "Print";
    if (!copy.empty())
        menu_btns[n++] = menu_copy_.c_str();
    menu_btns[n++] = "\n";
    if (del)
        menu_btns[n++] = "Delete";
    menu_btns[n++] = "Close";
    menu_btns[n++] = "";
    size_t slash = path.rfind('/');
    std::string name = slash == std::string::npos ? path
                                                   : path.substr(slash + 1);
    // The folder under the name (nothing at the top)
    std::string where = slash == std::string::npos ? ""
                                                   : path.substr(0, slash) + "/";
    lv_obj_t *m = lv_msgbox_create(nullptr, name.c_str(), where.c_str(),
                                   menu_btns, false);
    w_->dialog = m;
    style_dialog(m);
    lv_obj_set_height(lv_msgbox_get_btns(m), 2 * L->dialog_btn_h + 12);
    lv_obj_center(m);
    lv_obj_add_event_cb(
        m,
        [](lv_event_t *e) {
            auto *self = (PlotterUi *)lv_event_get_user_data(e);
            lv_obj_t *mb = lv_event_get_current_target(e);
            const char *t = lv_msgbox_get_active_btn_text(mb);
            std::string b = t ? t : "";
            lv_msgbox_close(mb);
            self->w_->dialog = nullptr;
            const std::string path = self->pending_file_;
            if (b == "Print") {
                self->confirm_replace(path, true);
            } else if (b == "Delete") {
                self->confirm_delete(path);
            } else if (!b.empty() && b == self->menu_copy_) {
                self->confirm_replace(path, false);
            }
        },
        LV_EVENT_VALUE_CHANGED, this);
}

// Print or copy path; first ask when that replaces another file
void
PlotterUi::confirm_replace(const std::string &path, bool print)
{
    pending_file_ = path;
    auto go = [this, print] {
        if (print) {
            backend_.start_print(pending_file_);
            show_tab(TAB_STATUS);
        } else {
            backend_.copy_file(pending_file_);
        }
    };
    std::string r = backend_.replaces(path, print);
    if (r.empty()) {
        go();
        return;
    }
    confirm("Replace file?",
            (r + "\nis replaced by this one.").c_str(), "Replace", go);
}

void
PlotterUi::confirm_delete(const std::string &path)
{
    pending_file_ = path;
    confirm("Delete file?", (path + "\n\nThis cannot be undone.").c_str(),
            "Delete", [this] { backend_.delete_file(pending_file_); });
}

void
PlotterUi::update_file_job()
{
    std::string job = backend_.file_job();
    bool files_tab = w_->tabview
                     && lv_tabview_get_tab_act(w_->tabview) == TAB_FILES;
    uint32_t seq = backend_.files_seq();
    if (seq != files_seq_) {
        files_seq_ = seq;
        if (files_tab)
            refresh_files(); // sets the title (the job's, below)
    }
    if (job != file_job_) {
        bool ended = job.empty();
        file_job_ = job;
        if (!ended)
            set_text(w_->file_count, job.c_str());
        else if (files_tab)
            refresh_files();
    }
    std::string n = backend_.take_notice();
    if (!n.empty())
        show_notice(n);
}

void
PlotterUi::confirm_print(const std::string &filename)
{
    pending_file_ = filename;
    confirm("Start print?", filename.c_str(), "Print", [this] {
        backend_.start_print(pending_file_);
        show_tab(TAB_STATUS);
    });
}

void
PlotterUi::confirm_cancel()
{
    confirm("Cancel print?", "The print stops and cannot be resumed.", "Stop",
            [this] { backend_.run_gcode("CANCEL_PRINT"); });
}

void
PlotterUi::confirm_estop()
{
    confirm("Emergency stop?",
            "The motors stop at once. Restart afterwards.", "E-stop",
            [this] { backend_.emergency_stop(); });
}

void
PlotterUi::confirm_restart()
{
    confirm("Restart?",
            "The MCU and this board restart (FIRMWARE_RESTART).", "Restart",
            [this] { backend_.restart(); });
}

void
PlotterUi::close_dialog()
{
    if (w_->dialog) {
        lv_msgbox_close(w_->dialog);
        w_->dialog = nullptr;
    }
}

void
PlotterUi::show_notice(const std::string &msg)
{
    show_error(msg);
    lv_obj_set_style_bg_color(w_->toast, lv_palette_darken(LV_PALETTE_GREEN, 3),
                              0);
}

void
PlotterUi::show_error(const std::string &msg)
{
    lv_obj_set_style_bg_color(w_->toast, lv_palette_darken(LV_PALETTE_RED, 2),
                              0);
    set_text(w_->toast_label, msg.c_str());
    set_visible(w_->toast, true);
    lv_obj_move_foreground(w_->toast);
    if (!w_->toast_timer) {
        w_->toast_timer = lv_timer_create(
            [](lv_timer_t *t) {
                auto *self = (PlotterUi *)t->user_data;
                set_visible(self->w_->toast, false);
                lv_timer_pause(t);
            },
            5000, this);
    }
    lv_timer_reset(w_->toast_timer);
    lv_timer_resume(w_->toast_timer);
}

void
PlotterUi::on_timer(lv_timer_t *t)
{
    ((PlotterUi *)t->user_data)->update();
}

void
PlotterUi::update()
{
    PrinterSnapshot s = backend_.snapshot();
    if (w_->wifi_page)
        update_wifi();
    if (backend_.wifi_supported())
        update_qr();
    update_file_job();
    // System tab: once a second while shown (memory, uptime change)
    if (++ticks_ % 2 == 0 && w_->tabview
        && lv_tabview_get_tab_act(w_->tabview) == TAB_SYSTEM)
        update_system();
    if (!first_update_ && s.seq == last_seq_)
        return;
    if (!first_update_ && s.error_seq != last_error_seq_
        && !s.last_error.empty())
        show_error(s.last_error);
    first_update_ = false;
    last_seq_ = s.seq;
    last_error_seq_ = s.error_seq;
    apply(s);
    snap_ = std::move(s);
}

void
PlotterUi::apply(const PrinterSnapshot &s)
{
    const std::string &ps = s.print.state;
    bool printing = ps == "printing", paused = ps == "paused";
    bool shutdown = !s.ready
                    && s.state_message.compare(0, 8, "Shutdown") == 0;

    // Header: state and live position
    const char *state;
    lv_palette_t color;
    if (shutdown) {
        state = "Shutdown";
        color = LV_PALETTE_RED;
    } else if (!s.ready) {
        state = "Starting";
        color = LV_PALETTE_ORANGE;
    } else if (printing) {
        state = "Printing";
        color = LV_PALETTE_GREEN;
    } else if (paused) {
        state = "Paused";
        color = LV_PALETTE_AMBER;
    } else if (s.busy || s.queued) {
        state = "Busy";
        color = LV_PALETTE_LIGHT_BLUE;
    } else {
        state = "Ready";
        color = LV_PALETTE_LIGHT_BLUE;
    }
    if (strcmp(lv_label_get_text(w_->state), state) != 0) {
        set_text(w_->state, state);
        lv_obj_set_style_bg_color(w_->state_dot, lv_palette_main(color), 0);
    }
    char buf[160];
    if (s.homed_axes.find('x') != std::string::npos
        && s.homed_axes.find('y') != std::string::npos) {
        snprintf(buf, sizeof(buf), "X %.1f", s.live_pos[0]);
        set_text(w_->pos_x, buf);
        snprintf(buf, sizeof(buf), "Y %.1f", s.live_pos[1]);
        set_text(w_->pos_y, buf);
    } else {
        set_text(w_->pos_x, "Not homed");
        set_text(w_->pos_y, "");
    }
    set_text(w_->pen, s.pen_value > 0. ? "Pen down" : "Pen up");

    // Status tab
    std::string name = s.print.filename;
    if (name.empty())
        name = "No file";
    set_text(w_->file, name.c_str());
    bool have_job = !s.print.filename.empty();
    set_visible(w_->bar, have_job && !shutdown);
    set_visible(w_->percent, have_job && !shutdown);
    set_visible(w_->times, !shutdown);
    int times_y = have_job ? L->times_y : L->times_y_idle;
    if (lv_obj_get_y(w_->times) != times_y)
        lv_obj_align(w_->times, LV_ALIGN_TOP_LEFT, 0, times_y);
    lv_bar_set_value(w_->bar, (int32_t)lround(s.progress * 1000.), LV_ANIM_OFF);
    snprintf(buf, sizeof(buf), "%d%%", (int)(s.progress * 100.));
    set_text(w_->percent, buf);
    std::string times = "Time " + fmt_duration(s.print.print_duration);
    std::string left;
    if (!have_job)
        times = "Choose a file in " LV_SYMBOL_DIRECTORY " Files to print.";
    else if (printing && s.progress > 0.01)
        left = "Left ~"
               + fmt_duration(s.print.print_duration * (1. - s.progress)
                              / s.progress);
    else if (ps == "complete")
        left = "Done";
    else if (ps == "cancelled")
        left = "Cancelled";
    else if (ps == "error")
        left = "Error";
    set_text(w_->times, times.c_str());
    set_text(w_->left, left.c_str());
    set_visible(w_->left, !shutdown);
    if (lv_obj_get_y(w_->left) != times_y)
        lv_obj_align(w_->left, LV_ALIGN_TOP_LEFT, w_->left_x, times_y);
    // Not ready: why (start-up, shutdown, the remote's connection)
    std::string msg = !s.ready ? s.state_message
                      : ps == "error" ? s.print.message
                                      : std::string();
    if (shutdown && backend_.can_restart())
        msg += "\nRestart in " LV_SYMBOL_SETTINGS " System.";
    set_text(w_->message, msg.c_str());
    set_visible(w_->message, !msg.empty());
    int msg_y = shutdown ? L->msg_y_shutdown : L->msg_y;
    if (lv_obj_get_y(w_->message) != msg_y)
        lv_obj_align(w_->message, LV_ALIGN_TOP_LEFT, 0, msg_y);

    // Left button: Pause / Resume during a job, Reprint after one
    bool reprint = !printing && !paused && have_job;
    const char *pause_text = paused    ? LV_SYMBOL_PLAY " Resume"
                             : reprint ? LV_SYMBOL_REFRESH " Reprint"
                                       : LV_SYMBOL_PAUSE " Pause";
    if (strcmp(lv_label_get_text(lv_obj_get_child(w_->btn_pause, 0)),
               pause_text) != 0) {
        set_button_text(w_->btn_pause, pause_text);
        lv_obj_set_style_bg_color(
            w_->btn_pause,
            lv_palette_main(paused    ? LV_PALETTE_GREEN
                            : reprint ? LV_PALETTE_BLUE
                                      : LV_PALETTE_AMBER),
            0);
    }
    bool job = s.ready && (printing || paused);
    set_visible(w_->speed_row, job);
    if (job) {
        snprintf(buf, sizeof(buf), "Speed %d%%", (int)lround(s.speed_factor));
        set_text(w_->speed, buf);
        snprintf(buf, sizeof(buf), "%d mm/s", (int)lround(s.live_velocity));
        set_text(w_->velocity, buf);
    }
    set_enabled(w_->btn_pause,
                s.ready
                    && (printing || paused
                        || (reprint && !s.busy && !s.queued)));
    set_enabled(w_->btn_cancel, s.ready && (printing || paused));

    // Move tab: only while idle
    bool idle = s.ready && !printing && !paused;
    set_enabled(w_->jog, idle);
    set_enabled(w_->btn_pen_up, idle && !s.pen_pin.empty());
    set_enabled(w_->btn_pen_down, idle && !s.pen_pin.empty());
    set_enabled(w_->btn_motors_off, idle);

    // Macros: not while printing (pen changes etc. while paused are fine)
    int macros_on = s.ready && !printing;
    if (macros_on != w_->macros_on) {
        w_->macros_on = macros_on;
        uint32_t n = lv_obj_get_child_cnt(w_->macro_list);
        for (uint32_t i = 0; i < n; i++)
            set_enabled(lv_obj_get_child(w_->macro_list, i), macros_on);
    }
    // System
    set_enabled(w_->btn_estop, s.ready);
    set_enabled(w_->btn_restart, backend_.can_restart());
}

} // namespace kl
