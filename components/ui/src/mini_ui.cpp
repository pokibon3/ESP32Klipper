// Small status screen with one button (see mini_ui.hpp).
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "ui/mini_ui.hpp"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "lvgl.h"

namespace kl {

namespace {

constexpr uint32_t kUpdateMs = 500;
constexpr uint32_t kFlashMs = 3000; // button / error message
constexpr uint32_t kInfoMs = 10000; // idle: status after a press

// Face (128x128): m5stack-avatar's default face for 320x240 (eyes r 8
// at (90, 93) and (230, 96), mouth centred at (163, 148), 90x4 closed to
// 50x60 open) scaled by the screen width (128 / 320) and 10 % more, the
// avatar's screen centre (160, 120) on the screen's centre
constexpr float kScale = 128.f / 320.f * 1.1f;
constexpr int sx(int x) { return 64 + (int)((x - 160) * kScale); }
constexpr int sy(int y) { return 64 + (int)((y - 120) * kScale); }
constexpr int sc(int v) { return (int)(v * kScale + .5f); }
constexpr int kEyeR = sc(8);
constexpr int kEyeX[2] = {sx(90), sx(230)}, kEyeY[2] = {sy(93), sy(96)};
constexpr int kMouthX = sx(163), kMouthY = sy(148) + 2;  // 2 px lower
constexpr int kMouthWMax = sc(90), kMouthWMin = sc(50);
constexpr int kMouthHMin = sc(4), kMouthHMax = sc(60);
constexpr int kEyeClosedH = sc(4);

void
set_text(lv_obj_t *label, const char *text)
{
    const char *old = lv_label_get_text(label);
    if (!old || strcmp(old, text) != 0)
        lv_label_set_text(label, text);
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
    long t = (long)(secs < 0. ? 0. : secs + .5);
    char buf[32];
    if (t >= 3600)
        snprintf(buf, sizeof(buf), "%ld:%02ld:%02ld", t / 3600, t / 60 % 60,
                 t % 60);
    else
        snprintf(buf, sizeof(buf), "%ld:%02ld", t / 60, t % 60);
    return buf;
}

lv_obj_t *
line_label(lv_obj_t *parent, int y)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_width(l, LV_HOR_RES - 4);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(l, 2, y);
    lv_label_set_text(l, "");
    return l;
}

} // namespace

struct MiniUi::Widgets {
    lv_obj_t *header = nullptr, *state = nullptr;
    lv_obj_t *net = nullptr, *net2 = nullptr;
    lv_obj_t *file = nullptr, *bar = nullptr, *percent = nullptr;
    lv_obj_t *info = nullptr, *hint = nullptr;
    lv_obj_t *hold_bar = nullptr;
    lv_obj_t *msg = nullptr;
    uint32_t msg_until = 0;
    lv_obj_t *face = nullptr, *eye[2] = {nullptr, nullptr}, *mouth = nullptr;
    lv_timer_t *face_timer = nullptr;
    // QR code for the phone (setup access point)
    lv_obj_t *qr = nullptr, *qr_code = nullptr, *qr_label = nullptr;
    std::string qr_text;
};

MiniUi::MiniUi(UiBackend &backend)
    : backend_(backend),
      w_(new Widgets)
{
}

MiniUi::~MiniUi()
{
    if (timer_)
        lv_timer_del(timer_);
    if (w_->face_timer)
        lv_timer_del(w_->face_timer);
    delete w_;
}

void
MiniUi::create()
{
    lv_obj_t *scr = lv_scr_act();
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_set_style_text_color(scr, lv_color_white(), 0);

    // Line layout (Montserrat 14: 16 px lines)
    //   0  state (colored bar)
    //  19  network, 35 second network line (access point password)
    //  53  file, 70 bar + percent, 88 time / position, 108 button hint
    w_->header = lv_obj_create(scr);
    lv_obj_remove_style_all(w_->header);
    lv_obj_set_size(w_->header, LV_HOR_RES, 18);
    lv_obj_set_style_bg_opa(w_->header, LV_OPA_COVER, 0);
    lv_obj_clear_flag(w_->header, LV_OBJ_FLAG_SCROLLABLE);
    w_->state = lv_label_create(w_->header);
    lv_obj_set_style_text_color(w_->state, lv_color_black(), 0);
    lv_obj_center(w_->state);
    lv_label_set_text(w_->state, "");

    w_->net = line_label(scr, 19);
    w_->net2 = line_label(scr, 35);
    // Access point names and long file names do not fit: scroll them
    lv_label_set_long_mode(w_->net, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_label_set_long_mode(w_->net2, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_style_text_color(w_->net, lv_palette_lighten(LV_PALETTE_CYAN, 2),
                                0);
    lv_obj_set_style_text_color(w_->net2,
                                lv_palette_lighten(LV_PALETTE_CYAN, 2), 0);
    w_->file = line_label(scr, 53);
    lv_label_set_long_mode(w_->file, LV_LABEL_LONG_SCROLL_CIRCULAR);

    w_->bar = lv_bar_create(scr);
    lv_obj_set_size(w_->bar, LV_HOR_RES - 46, 10);
    lv_obj_set_pos(w_->bar, 2, 74);
    lv_bar_set_range(w_->bar, 0, 1000);
    lv_obj_set_style_bg_color(w_->bar, lv_color_hex(0x303438), LV_PART_MAIN);
    lv_obj_set_style_bg_color(w_->bar, lv_palette_main(LV_PALETTE_BLUE),
                              LV_PART_INDICATOR);
    w_->percent = lv_label_create(scr);
    lv_obj_align(w_->percent, LV_ALIGN_TOP_RIGHT, -2, 70);
    lv_label_set_text(w_->percent, "");

    w_->info = line_label(scr, 90);
    lv_obj_set_style_text_color(w_->info, lv_palette_lighten(LV_PALETTE_GREY, 2),
                                0);
    w_->hint = line_label(scr, 110);
    lv_label_set_long_mode(w_->hint, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_style_text_color(w_->hint, lv_palette_main(LV_PALETTE_AMBER), 0);

    // Long press progress (over the hint line)
    w_->hold_bar = lv_bar_create(scr);
    lv_obj_set_size(w_->hold_bar, LV_HOR_RES - 4, 14);
    lv_obj_set_pos(w_->hold_bar, 2, 111);
    lv_bar_set_range(w_->hold_bar, 0, 100);
    lv_obj_set_style_bg_color(w_->hold_bar, lv_color_hex(0x303438),
                              LV_PART_MAIN);
    lv_obj_set_style_bg_color(w_->hold_bar, lv_palette_main(LV_PALETTE_AMBER),
                              LV_PART_INDICATOR);
    set_visible(w_->hold_bar, false);

    // Message box over the job lines (button actions, errors)
    w_->msg = lv_label_create(scr);
    lv_obj_set_size(w_->msg, LV_HOR_RES - 8, 54);
    lv_obj_set_pos(w_->msg, 4, 52);
    lv_label_set_long_mode(w_->msg, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_bg_opa(w_->msg, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(w_->msg, 4, 0);
    lv_obj_set_style_pad_all(w_->msg, 3, 0);
    lv_obj_set_style_text_color(w_->msg, lv_color_white(), 0);
    set_visible(w_->msg, false);

    // Face (idle), over everything but the hold bar and messages
    w_->face = lv_obj_create(scr);
    lv_obj_remove_style_all(w_->face);
    lv_obj_set_size(w_->face, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_style_bg_color(w_->face, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(w_->face, LV_OPA_COVER, 0);
    lv_obj_clear_flag(w_->face, LV_OBJ_FLAG_SCROLLABLE);
    for (auto &e : w_->eye) {
        e = lv_obj_create(w_->face);
        lv_obj_remove_style_all(e);
        lv_obj_set_style_bg_color(e, lv_color_white(), 0);
        lv_obj_set_style_bg_opa(e, LV_OPA_COVER, 0);
    }
    w_->mouth = lv_obj_create(w_->face);
    lv_obj_remove_style_all(w_->mouth);
    lv_obj_set_style_bg_color(w_->mouth, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(w_->mouth, LV_OPA_COVER, 0);
    set_visible(w_->face, false);
    w_->face_timer = lv_timer_create(on_face_timer, 50, this);
    lv_timer_pause(w_->face_timer);

    // QR code (white, the whole screen; one line of text under it), over
    // the face
    w_->qr = lv_obj_create(scr);
    lv_obj_remove_style_all(w_->qr);
    lv_obj_set_size(w_->qr, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_style_bg_color(w_->qr, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(w_->qr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(w_->qr, LV_OBJ_FLAG_SCROLLABLE);
    w_->qr_code = lv_qrcode_create(w_->qr, LV_VER_RES - 16, lv_color_black(),
                                   lv_color_white());
    lv_obj_align(w_->qr_code, LV_ALIGN_TOP_MID, 0, 0);
    w_->qr_label = lv_label_create(w_->qr);
    lv_obj_set_style_text_color(w_->qr_label, lv_color_black(), 0);
    lv_obj_set_width(w_->qr_label, LV_HOR_RES);
    lv_obj_set_style_text_align(w_->qr_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(w_->qr_label, LV_LABEL_LONG_DOT);
    lv_obj_align(w_->qr_label, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_label_set_text(w_->qr_label, "");
    set_visible(w_->qr, false);

    timer_ = lv_timer_create(on_timer, kUpdateMs, this);
    update();
}

void
MiniUi::show_face(bool on)
{
    if (on == !lv_obj_has_flag(w_->face, LV_OBJ_FLAG_HIDDEN))
        return;
    set_visible(w_->face, on);
    if (on) {
        next_blink_ = lv_tick_get() + 2000;
        blink_end_ = 0;
        draw_face();
        lv_obj_move_foreground(w_->face);
        lv_obj_move_foreground(w_->hold_bar);
        lv_obj_move_foreground(w_->msg);
        lv_timer_resume(w_->face_timer);
    } else {
        lv_timer_pause(w_->face_timer);
    }
}

void
MiniUi::draw_face()
{
    uint32_t now = lv_tick_get();
    bool closed = blink_end_ && (int32_t)(now - blink_end_) < 0;
    // Breath: the face bobs up and down (m5stack-avatar: 3.3 s, parts
    // +-3 px, the mouth +-5 px at 320x240)
    float b = sinf((float)(now % 3300) * 6.2832f / 3300.f);
    int by = (int)lroundf(b * 3 * kScale);
    int mby = (int)lroundf(b * 5 * kScale);
    for (int i = 0; i < 2; i++) {
        lv_obj_t *e = w_->eye[i];
        int w = 2 * kEyeR, h = closed ? kEyeClosedH : 2 * kEyeR;
        int x = kEyeX[i] - kEyeR, y = kEyeY[i] - h / 2 + by;
        if (lv_obj_get_height(e) != h || lv_obj_get_width(e) != w)
            lv_obj_set_size(e, w, h);
        if (lv_obj_get_x(e) != x || lv_obj_get_y(e) != y)
            lv_obj_set_pos(e, x, y);
        lv_obj_set_style_radius(e, closed ? 0 : LV_RADIUS_CIRCLE, 0);
    }
    // The mouth opens with the button hold (taller and narrower)
    int mh = kMouthHMin + (int)((kMouthHMax - kMouthHMin) * hold_);
    int mw = kMouthWMax - (int)((kMouthWMax - kMouthWMin) * hold_);
    int mx = kMouthX - mw / 2, my = kMouthY - mh / 2 + by + mby;
    if (lv_obj_get_height(w_->mouth) != mh || lv_obj_get_width(w_->mouth) != mw)
        lv_obj_set_size(w_->mouth, mw, mh);
    if (lv_obj_get_x(w_->mouth) != mx || lv_obj_get_y(w_->mouth) != my)
        lv_obj_set_pos(w_->mouth, mx, my);
}

void
MiniUi::on_face_timer(lv_timer_t *t)
{
    auto *self = (MiniUi *)t->user_data;
    uint32_t now = lv_tick_get();
    if (self->blink_end_ && (int32_t)(now - self->blink_end_) >= 0)
        self->blink_end_ = 0;
    if ((int32_t)(now - self->next_blink_) >= 0) {
        // As m5stack-avatar: closed 300-490 ms, open 2.5-4.4 s
        self->rand_ = self->rand_ * 1103515245u + 12345u;
        uint32_t r1 = (self->rand_ >> 16) % 20;
        self->rand_ = self->rand_ * 1103515245u + 12345u;
        uint32_t r2 = (self->rand_ >> 16) % 20;
        self->blink_end_ = now + 300 + 10 * r1;
        self->next_blink_ = self->blink_end_ + 2500 + 100 * r2;
    }
    self->draw_face();
}

void
MiniUi::on_timer(lv_timer_t *t)
{
    ((MiniUi *)t->user_data)->update();
}

void
MiniUi::flash(const std::string &msg, uint32_t color)
{
    set_text(w_->msg, msg.c_str());
    lv_obj_set_style_bg_color(w_->msg, lv_color_hex(color), 0);
    set_visible(w_->msg, true);
    lv_obj_move_foreground(w_->msg);
    w_->msg_until = lv_tick_get() + kFlashMs;
}

void
MiniUi::update()
{
    PrinterSnapshot s = backend_.snapshot();
    if (!lv_obj_has_flag(w_->msg, LV_OBJ_FLAG_HIDDEN)
        && (int32_t)(lv_tick_get() - w_->msg_until) >= 0)
        set_visible(w_->msg, false);
    // Network lines change without a printer change: once a second
    bool net_tick = ++ticks_ % 2 == 0;
    if (!first_update_ && s.seq == last_seq_ && !net_tick)
        return;
    if (!first_update_ && s.error_seq != last_error_seq_
        && !s.last_error.empty())
        flash(s.last_error, 0xb71c1c);
    first_update_ = false;
    last_seq_ = s.seq;
    last_error_seq_ = s.error_seq;
    apply(s);
    snap_ = std::move(s);
}

void
MiniUi::apply(const PrinterSnapshot &s)
{
    const std::string &ps = s.print.state;
    bool printing = ps == "printing", paused = ps == "paused";
    bool shutdown = !s.ready
                    && s.state_message.compare(0, 8, "Shutdown") == 0;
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
        lv_obj_set_style_bg_color(w_->header, lv_palette_main(color), 0);
    }

    // Network: address and network name, or the access point's name and
    // password
    auto net = backend_.wifi_short_status();
    set_text(w_->net, net.size() > 0 ? net[0].c_str() : "");
    set_text(w_->net2, net.size() > 1 ? net[1].c_str() : "");

    bool have_job = !s.print.filename.empty();
    std::string name = have_job ? s.print.filename : "No file";
    size_t slash = name.rfind('/');
    if (slash != std::string::npos)
        name = name.substr(slash + 1);
    set_text(w_->file, name.c_str());
    set_visible(w_->bar, have_job);
    set_visible(w_->percent, have_job);
    lv_bar_set_value(w_->bar, (int32_t)lround(s.progress * 1000.), LV_ANIM_OFF);
    char buf[64];
    snprintf(buf, sizeof(buf), "%d%%", (int)(s.progress * 100.));
    set_text(w_->percent, buf);

    std::string info;
    if (printing || paused) {
        info = fmt_duration(s.print.print_duration);
        if (printing && s.progress > 0.01)
            info += " left "
                    + fmt_duration(s.print.print_duration * (1. - s.progress)
                                   / s.progress);
    } else if (s.homed_axes.find('x') != std::string::npos
               && s.homed_axes.find('y') != std::string::npos) {
        snprintf(buf, sizeof(buf), "X%.1f Y%.1f", s.live_pos[0],
                 s.live_pos[1]);
        info = buf;
    } else {
        info = ps == "complete"    ? "Done"
               : ps == "cancelled" ? "Cancelled"
               : ps == "error"     ? "Error"
                                   : "Not homed";
    }
    set_text(w_->info, info.c_str());

    // Idle: the face, unless the status was asked for
    idle_ = s.ready && !printing && !paused && !s.busy && !s.queued;
    bool asked = (int32_t)(lv_tick_get() - info_until_) < 0;
    show_face(idle_ && !asked);

    // Setup access point open (no network): the QR code for the phone,
    // over the face, unless a job runs or the status was asked for
    WifiQr q;
    bool qr = backend_.wifi_qr(&q) && q.setup && !q.text.empty() && !printing
              && !paused && !asked;
    if (qr && q.text != w_->qr_text) {
        w_->qr_text = q.text;
        lv_qrcode_update(w_->qr_code, q.text.data(), q.text.size());
    }
    if (qr)
        set_text(w_->qr_label, q.title.c_str());
    if (qr && lv_obj_has_flag(w_->qr, LV_OBJ_FLAG_HIDDEN)) {
        set_visible(w_->qr, true);
        lv_obj_move_foreground(w_->qr);
        lv_obj_move_foreground(w_->msg);
        lv_obj_move_foreground(w_->hold_bar);
    } else if (!qr) {
        set_visible(w_->qr, false);
    }

    // What the button does now
    std::string hint;
    if (printing)
        hint = "Press: pause  Hold: stop";
    else if (paused)
        hint = "Press: resume  Hold: stop";
    else if (shutdown && backend_.can_restart())
        hint = "Hold: restart";
    else if (s.ready) {
        // The keys and their files ("G7: card  G8: test")
        for (const auto &kf : s.button_files) {
            // Keys are named by their pin (g7, g8); others (an old
            // hold_file) are not keys
            const std::string &n = kf.first;
            if (kf.second.empty() || n.size() < 2 || n[0] != 'g'
                || n.find_first_not_of("0123456789", 1) != std::string::npos)
                continue;
            std::string f = kf.second;
            size_t sl = f.rfind('/');
            if (sl != std::string::npos)
                f = f.substr(sl + 1);
            size_t dot = f.rfind('.');
            if (dot != std::string::npos && dot > 0)
                f = f.substr(0, dot);
            std::string k = kf.first;
            for (char &c : k)
                c = (char)toupper((unsigned char)c);
            hint += (hint.empty() ? "" : "  ") + k + ": " + f;
        }
    }
    set_text(w_->hint, hint.c_str());
}

void
MiniUi::press()
{
    const std::string &ps = snap_.print.state;
    if (ps == "printing") {
        backend_.run_gcode("PAUSE");
        flash("Pause", 0x8d6e00);
    } else if (ps == "paused") {
        backend_.run_gcode("RESUME");
        flash("Resume", 0x1b5e20);
    } else if (!lv_obj_has_flag(w_->qr, LV_OBJ_FLAG_HIDDEN)) {
        // QR code: the status (access point name, password) for a while
        info_until_ = lv_tick_get() + kInfoMs;
        apply(snap_);
    } else if (idle_) {
        // Status (address etc.) for a while, or back to the face
        bool face = !lv_obj_has_flag(w_->face, LV_OBJ_FLAG_HIDDEN);
        info_until_ = face ? lv_tick_get() + kInfoMs : lv_tick_get();
        show_face(!face);
    }
}

void
MiniUi::hold()
{
    const PrinterSnapshot &s = snap_;
    const std::string &ps = s.print.state;
    bool shutdown = !s.ready
                    && s.state_message.compare(0, 8, "Shutdown") == 0;
    if (ps == "printing" || ps == "paused") {
        backend_.run_gcode("CANCEL_PRINT");
        flash("Cancel print", 0xb71c1c);
    } else if (shutdown && backend_.can_restart()) {
        flash("Restart", 0x0d47a1);
        lv_refr_now(nullptr);
        backend_.restart();
    }
}

std::string
MiniUi::key_file(const PrinterSnapshot &s, const std::string &key)
{
    for (const auto &kf : s.button_files)
        if (kf.first == key)
            return kf.second;
    return "";
}

void
MiniUi::key_hold(const std::string &key)
{
    const PrinterSnapshot &s = snap_;
    const std::string &ps = s.print.state;
    std::string f = key_file(s, key);
    std::string k = key;
    for (char &c : k)
        c = (char)toupper((unsigned char)c);
    if (f.empty()) {
        flash(k + ": no file in printer.cfg", 0x8d6e00);
    } else if (!s.ready || ps == "printing" || ps == "paused" || s.busy
               || s.queued) {
        flash(k + ": not now (busy)", 0x8d6e00);
    } else {
        backend_.run_gcode("SDCARD_PRINT_FILE FILENAME=" + f,
                           "Print started by the " + k + " key");
        flash("Print " + f, 0x0d47a1);
    }
}

void
MiniUi::holding(float fraction)
{
    hold_ = fraction;
    if (!lv_obj_has_flag(w_->face, LV_OBJ_FLAG_HIDDEN))
        draw_face();
    // The bar only when the hold does something (keys: always)
    const std::string &ps = snap_.print.state;
    bool shutdown = !snap_.ready
                    && snap_.state_message.compare(0, 8, "Shutdown") == 0;
    bool useful = key_bar_ || ps == "printing" || ps == "paused"
                  || (shutdown && backend_.can_restart());
    bool show = fraction > 0.f && useful;
    set_visible(w_->hold_bar, show);
    if (show) {
        lv_bar_set_value(w_->hold_bar,
                         (int32_t)(fraction > 1.f ? 100 : fraction * 100.f),
                         LV_ANIM_OFF);
        lv_obj_move_foreground(w_->hold_bar);
    }
}

void
MiniUi::key_holding(float fraction)
{
    key_bar_ = true;
    holding(fraction);
    key_bar_ = false;
}

void
MiniUi::reset_holding(float fraction)
{
    if (fraction < 0.f) {
        // Let go before the time: nothing changes
        set_visible(w_->msg, false);
        set_visible(w_->hold_bar, false);
        lv_obj_set_style_bg_color(w_->hold_bar,
                                  lv_palette_main(LV_PALETTE_AMBER),
                                  LV_PART_INDICATOR);
        return;
    }
    set_text(w_->msg, "Keep holding: reset WiFi");
    lv_obj_set_style_bg_color(w_->msg, lv_color_hex(0xb71c1c), 0);
    set_visible(w_->msg, true);
    lv_obj_move_foreground(w_->msg);
    w_->msg_until = lv_tick_get() + kFlashMs;
    lv_obj_set_style_bg_color(w_->hold_bar, lv_palette_main(LV_PALETTE_RED),
                              LV_PART_INDICATOR);
    lv_bar_set_value(w_->hold_bar,
                     (int32_t)(fraction > 1.f ? 100 : fraction * 100.f),
                     LV_ANIM_OFF);
    set_visible(w_->hold_bar, true);
    lv_obj_move_foreground(w_->hold_bar);
}

void
MiniUi::reset_hold()
{
    backend_.wifi_forget();
    set_visible(w_->hold_bar, false);
    lv_obj_set_style_bg_color(w_->hold_bar, lv_palette_main(LV_PALETTE_AMBER),
                              LV_PART_INDICATOR);
    flash("WiFi settings erased", 0x1b5e20);
}

} // namespace kl
