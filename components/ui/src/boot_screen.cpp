// Start-up screen (see boot_screen.hpp).
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "ui/boot_screen.hpp"

#include <cstring>
#include <mutex>
#include <vector>

#include "lvgl.h"

#ifndef KL_VERSION
#define KL_VERSION "unknown"
#endif

// The "Pochitron2" logo (splash_logo.c, tools/make_splash_logo.py)
extern "C" {
extern const lv_img_dsc_t splash_logo_small, splash_logo_medium,
    splash_logo_large;
}

namespace kl {
namespace boot {
namespace {

struct Step {
    std::string name, text;
    State st;
};

std::mutex lock;
std::vector<Step> steps;
std::vector<std::function<void()>> posted;
uint32_t seq = 0;           // steps changed
int finished = 0;           // 0 running, 1 done, 2 done with a failure

// LVGL task only
lv_obj_t *page, *title, *version, *lines, *reset_bar, *hint;
// The splash: logo, version, the step in progress and a running bar
lv_obj_t *splash, *status, *track, *runner;
lv_timer_t *timer;
uint32_t shown_seq = ~0u, done_at = 0, close_ms = 0;
bool small, list_mode;

constexpr uint32_t kCloseMs = 1200;     // "Ready" stays this long
constexpr uint32_t kCloseWarnMs = 4000; // ... with a warning (setup AP)
constexpr uint32_t kAccent = 0xff6a1a;  // orange
constexpr uint32_t kBgTop = 0x05080c, kBgBottom = 0x18212d;

const char *
color(State s)
{
    switch (s) {
    case OK: return "66bb6a";
    case WARN: return "ffb300";
    case FAIL: return "ef5350";
    default: return "9e9e9e";
    }
}

// '#' starts a colour in a recoloured label
std::string
plain(const std::string &s)
{
    std::string o;
    for (char c : s)
        o += c == '#' ? ' ' : c;
    return o;
}

void
anim(lv_obj_t *o, lv_anim_exec_xcb_t cb, int32_t from, int32_t to,
     uint32_t ms, uint32_t delay, bool repeat = false)
{
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, o);
    lv_anim_set_exec_cb(&a, cb);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_time(&a, ms);
    lv_anim_set_delay(&a, delay);
    lv_anim_set_path_cb(&a, repeat ? lv_anim_path_ease_in_out
                                   : lv_anim_path_ease_out);
    if (repeat) {
        lv_anim_set_playback_time(&a, ms);
        lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    }
    lv_anim_start(&a);
}

void
set_x(void *o, int32_t v)
{
    lv_obj_set_x((lv_obj_t *)o, (lv_coord_t)v);
}

void
set_w(void *o, int32_t v)
{
    lv_obj_set_width((lv_obj_t *)o, (lv_coord_t)v);
}

void
set_opa(void *o, int32_t v)
{
    lv_obj_set_style_opa((lv_obj_t *)o, (lv_opa_t)v, 0);
}

lv_obj_t *
logo_img(lv_obj_t *parent, const lv_img_dsc_t *d, uint32_t col)
{
    lv_obj_t *i = lv_img_create(parent);
    lv_img_set_src(i, d);
    lv_obj_set_style_img_recolor(i, lv_color_hex(col), 0);
    lv_obj_set_style_img_recolor_opa(i, LV_OPA_COVER, 0);
    return i;
}

void
build_splash()
{
    const int w = LV_HOR_RES, h = LV_VER_RES;
    const lv_img_dsc_t *d = w >= 460 ? &splash_logo_large
                            : w >= 300 ? &splash_logo_medium
                                       : &splash_logo_small;
    const int lw = d->header.w, lh = d->header.h;
    const int sh = small ? 1 : w >= 460 ? 3 : 2; // shadow offset
    splash = lv_obj_create(page);
    lv_obj_remove_style_all(splash);
    lv_obj_set_size(splash, w, h);
    lv_obj_set_pos(splash, 0, 0);
    lv_obj_clear_flag(splash, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(splash, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_add_flag(splash, LV_OBJ_FLAG_FLOATING);

    // The logo in white over an orange shadow, slid in from the left
    const int ly = h / 2 - lh - (small ? 10 : h / 12);
    const int lx = (w - lw) / 2;
    lv_obj_t *box = lv_obj_create(splash);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, lw + sh, lh + sh);
    lv_obj_set_pos(box, lx, ly);
    lv_obj_t *shadow = logo_img(box, d, kAccent);
    lv_obj_set_pos(shadow, sh, sh);
    lv_obj_t *logo = logo_img(box, d, 0xffffff);
    lv_obj_set_pos(logo, 0, 0);
    anim(box, set_x, lx - w / 6, lx, 550, 100);
    anim(box, set_opa, 0, 255, 450, 100);

    // An orange rule under it, drawn out from the left
    lv_obj_t *rule = lv_obj_create(splash);
    lv_obj_remove_style_all(rule);
    lv_obj_set_style_bg_color(rule, lv_color_hex(kAccent), 0);
    lv_obj_set_style_bg_grad_color(rule, lv_color_hex(kBgBottom), 0);
    lv_obj_set_style_bg_grad_dir(rule, LV_GRAD_DIR_HOR, 0);
    lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, 0);
    lv_obj_set_height(rule, small ? 2 : 3);
    lv_obj_set_pos(rule, lx, ly + lh + sh + (small ? 4 : 8));
    lv_obj_set_width(rule, 0);
    anim(rule, set_w, 0, lw, 700, 350);

    // ESP32Klipper and its version (on its own line on a small screen,
    // cut with "..." rather than wrapped)
    lv_obj_t *ver = lv_label_create(splash);
    lv_label_set_recolor(ver, true);
    lv_obj_set_style_text_font(ver, small ? &lv_font_montserrat_12
                                          : &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(ver, lv_color_hex(0x8a96a8), 0);
    lv_obj_set_style_text_align(ver, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(ver, LV_LABEL_LONG_DOT);
    lv_obj_set_size(ver, w - 4, small ? 15 : 18);
    lv_label_set_text(ver, small ? "#ffffff ESP32Klipper#"
                                 : "#ffffff ESP32Klipper#  " KL_VERSION);
    const int vy = ly + lh + sh + (small ? 9 : 20);
    lv_obj_set_pos(ver, 2, vy);
    lv_obj_set_style_opa(ver, 0, 0);
    anim(ver, set_opa, 0, 255, 500, 650);
    if (small) {
        lv_obj_t *v2 = lv_label_create(splash);
        lv_obj_set_style_text_font(v2, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(v2, lv_color_hex(0x8a96a8), 0);
        lv_obj_set_style_text_align(v2, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(v2, LV_LABEL_LONG_DOT);
        lv_obj_set_size(v2, w - 4, 15);
        lv_label_set_text(v2, KL_VERSION);
        lv_obj_set_pos(v2, 2, vy + 14);
        lv_obj_set_style_opa(v2, 0, 0);
        anim(v2, set_opa, 0, 255, 500, 650);
    }

    // At the bottom: the step in progress over a thin track with a runner
    const int tw = small ? w - 24 : w * 3 / 5;
    const int ty = h - (small ? 8 : 18);
    track = lv_obj_create(splash);
    lv_obj_remove_style_all(track);
    lv_obj_set_style_bg_color(track, lv_color_hex(0x2a3442), 0);
    lv_obj_set_style_bg_opa(track, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(track, 2, 0);
    lv_obj_set_style_clip_corner(track, true, 0);
    lv_obj_set_size(track, tw, small ? 2 : 3);
    lv_obj_set_pos(track, (w - tw) / 2, ty);
    lv_obj_clear_flag(track, LV_OBJ_FLAG_SCROLLABLE);
    runner = lv_obj_create(track);
    lv_obj_remove_style_all(runner);
    lv_obj_set_style_bg_color(runner, lv_color_hex(kAccent), 0);
    lv_obj_set_style_bg_opa(runner, LV_OPA_COVER, 0);
    lv_obj_set_size(runner, tw / 4, small ? 2 : 3);
    anim(runner, set_x, -tw / 4, tw, 900, 0, true);
    status = lv_label_create(splash);
    lv_label_set_recolor(status, true);
    lv_obj_set_style_text_font(status, small ? &lv_font_montserrat_12
                                             : &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(status, lv_color_hex(0x6c7888), 0);
    lv_obj_set_style_text_align(status, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(status, LV_LABEL_LONG_DOT);
    lv_obj_set_size(status, w - 8, small ? 15 : 18);
    lv_obj_set_pos(status, 4, ty - (small ? 16 : 22));
    lv_label_set_text(status, "");
}

// From the splash to the list of steps (a failure, the WiFi reset)
void
show_list()
{
    if (list_mode)
        return;
    list_mode = true;
    lv_anim_del(runner, nullptr);
    lv_obj_add_flag(splash, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_bg_grad_dir(page, LV_GRAD_DIR_NONE, 0);
    lv_obj_clear_flag(title, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(lines, LV_OBJ_FLAG_HIDDEN);
    if (!small)
        lv_obj_clear_flag(version, LV_OBJ_FLAG_HIDDEN);
}

void
render()
{
    std::string t, st_text;
    int fin;
    bool fail = false, warn = false;
    {
        std::lock_guard<std::mutex> g(lock);
        if (seq == shown_seq && !(finished && !done_at))
            return;
        shown_seq = seq;
        const Step *cur = nullptr; // the splash's line: the step not done
        for (const auto &s : steps) {
            if (!t.empty())
                t += '\n';
            const char *mark = s.st == OK     ? LV_SYMBOL_OK
                               : s.st == FAIL ? LV_SYMBOL_CLOSE
                               : s.st == WARN ? LV_SYMBOL_WARNING
                                              : LV_SYMBOL_REFRESH;
            // Small screen: done steps by name only (room for the one
            // in progress or the failure)
            t += std::string("#") + color(s.st) + " " + mark + "# "
                 + plain(s.name);
            if (!small)
                t += ":  " + plain(s.text);
            else if (s.st != OK)
                t += " " + plain(s.text);
            fail |= s.st == FAIL;
            warn |= s.st == WARN;
            if (s.st != OK || !cur || cur->st == OK)
                cur = s.st == OK && cur && cur->st != OK ? cur : &s;
        }
        fin = finished;
        if (fin == 1 && !warn)
            st_text = "#66bb6a " LV_SYMBOL_OK " Ready#";
        else if (cur)
            st_text = std::string("#") + color(cur->st) + " " + plain(cur->name)
                      + "#  " + plain(cur->text);
    }
    lv_label_set_text(lines, t.c_str());
    lv_label_set_text(status, st_text.c_str());
    if (fail || fin == 2)
        show_list();
    if (fin == 1 && !list_mode) {
        lv_anim_del(runner, nullptr);
        lv_obj_set_x(runner, 0);
        lv_obj_set_width(runner, lv_obj_get_width(track));
        close_ms = warn ? kCloseWarnMs : kCloseMs;
    }
    if (fin) {
        lv_label_set_text(hint, fin == 2 ? (small ? "Press: close"
                                                  : "Tap to close")
                                         : "");
        lv_obj_clear_flag(hint, LV_OBJ_FLAG_HIDDEN);
    }
}

void
on_timer(lv_timer_t *)
{
    std::vector<std::function<void()>> run;
    int fin;
    {
        std::lock_guard<std::mutex> g(lock);
        run.swap(posted);
        fin = finished;
    }
    for (auto &f : run)
        f();
    if (!page)
        return;
    render();
    if (fin && !done_at)
        done_at = lv_tick_get();
    if (fin == 1 && lv_tick_elaps(done_at) >= (close_ms ? close_ms : kCloseMs))
        close();
}

} // namespace

void
step(const std::string &name, const std::string &text, State st)
{
    std::lock_guard<std::mutex> g(lock);
    seq++;
    for (auto &s : steps) {
        if (s.name == name) {
            s.text = text;
            s.st = st;
            return;
        }
    }
    steps.push_back({name, text, st});
}

void
finish(bool keep)
{
    std::lock_guard<std::mutex> g(lock);
    if (!finished)
        finished = keep ? 2 : 1;
    seq++;
}

void
post(std::function<void()> fn)
{
    std::lock_guard<std::mutex> g(lock);
    posted.push_back(std::move(fn));
}

void
create()
{
    small = LV_HOR_RES < 200;
    page = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(page);
    lv_obj_set_size(page, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_style_bg_color(page, lv_color_hex(kBgTop), 0);
    lv_obj_set_style_bg_grad_color(page, lv_color_hex(kBgBottom), 0);
    lv_obj_set_style_bg_grad_dir(page, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(page, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(page, lv_color_white(), 0);
    lv_obj_set_style_text_font(page, &lv_font_montserrat_14, 0);
    lv_obj_set_style_pad_all(page, small ? 2 : 10, 0);
    lv_obj_add_flag(page, LV_OBJ_FLAG_CLICKABLE); // the screen below waits
    lv_obj_clear_flag(page, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(
        page,
        [](lv_event_t *) {
            if (closable())
                close();
        },
        LV_EVENT_CLICKED, nullptr);
    // The list of steps, shown when something fails
    title = lv_label_create(page);
    lv_obj_set_style_text_font(title, small ? &lv_font_montserrat_14
                                            : &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(title, lv_palette_lighten(LV_PALETTE_BLUE, 2),
                                0);
    lv_label_set_text(title, "ESP32Klipper");
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 0, 0);
    // The version under it (big screens: there is room for the steps)
    version = lv_label_create(page);
    lv_obj_set_style_text_color(version, lv_color_hex(0x8a96a8), 0);
    lv_obj_set_size(version, lv_pct(100), 18);
    lv_label_set_long_mode(version, LV_LABEL_LONG_DOT);
    lv_label_set_text(version, KL_VERSION);
    lv_obj_align(version, LV_ALIGN_TOP_LEFT, 0, 24);
    lv_obj_add_flag(version, LV_OBJ_FLAG_HIDDEN);
    lines = lv_label_create(page);
    lv_label_set_recolor(lines, true);
    lv_obj_set_width(lines, lv_pct(100));
    lv_label_set_long_mode(lines, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(lines, small ? 0 : 4, 0);
    lv_obj_align(lines, LV_ALIGN_TOP_LEFT, 0, small ? 18 : 46);
    lv_label_set_text(lines, "");
    lv_obj_add_flag(title, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(lines, LV_OBJ_FLAG_HIDDEN);
    build_splash();
    hint = lv_label_create(page);
    lv_obj_set_style_text_color(hint, lv_palette_main(LV_PALETTE_AMBER), 0);
    lv_obj_set_style_bg_color(hint, lv_color_hex(0x101316), 0);
    lv_obj_set_style_bg_opa(hint, LV_OPA_COVER, 0);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_label_set_text(hint, "");
    lv_obj_add_flag(hint, LV_OBJ_FLAG_HIDDEN);
    reset_bar = lv_bar_create(page);
    lv_obj_set_size(reset_bar, lv_pct(100), small ? 10 : 14);
    lv_obj_align(reset_bar, LV_ALIGN_BOTTOM_MID, 0, small ? -18 : -24);
    lv_bar_set_range(reset_bar, 0, 100);
    lv_obj_set_style_bg_color(reset_bar, lv_palette_main(LV_PALETTE_RED),
                              LV_PART_INDICATOR);
    lv_obj_add_flag(reset_bar, LV_OBJ_FLAG_HIDDEN);
    timer = lv_timer_create(on_timer, 100, nullptr);
    render();
}

bool
visible()
{
    return page != nullptr;
}

bool
closable()
{
    std::lock_guard<std::mutex> g(lock);
    return page && finished;
}

void
close()
{
    if (!page)
        return;
    lv_anim_del(runner, nullptr);
    // Fade out to the printer's screen
    lv_obj_fade_out(page, 300, 0);
    lv_obj_del_delayed(page, 320);
    page = nullptr;
    // The timer stays: it still runs what post() sends
}

void
reset_holding(float fraction)
{
    if (!page)
        return;
    show_list();
    if (fraction < 0.f) {
        lv_obj_add_flag(reset_bar, LV_OBJ_FLAG_HIDDEN);
        step("WiFi reset", "cancelled", WARN);
        return;
    }
    lv_obj_clear_flag(reset_bar, LV_OBJ_FLAG_HIDDEN);
    lv_bar_set_value(reset_bar, (int32_t)(fraction * 100.f), LV_ANIM_OFF);
    if (fraction >= 1.f)
        step("WiFi reset", "settings erased", OK);
    else
        step("WiFi reset", "keep holding", WARN);
}

} // namespace boot
} // namespace kl
