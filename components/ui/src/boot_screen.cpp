// Start-up screen (see boot_screen.hpp).
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "ui/boot_screen.hpp"

#include <cstring>
#include <mutex>
#include <vector>

#include "lvgl.h"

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
lv_obj_t *page, *title, *lines, *reset_bar, *hint;
lv_timer_t *timer;
uint32_t shown_seq = ~0u, done_at = 0;
bool small;

constexpr uint32_t kCloseMs = 1200; // "Ready" stays this long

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
render()
{
    std::string t;
    int fin;
    {
        std::lock_guard<std::mutex> g(lock);
        if (seq == shown_seq && !(finished && !done_at))
            return;
        shown_seq = seq;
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
        }
        fin = finished;
    }
    lv_label_set_text(lines, t.c_str());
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
    if (fin == 1 && lv_tick_elaps(done_at) >= kCloseMs)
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
    lv_obj_set_style_bg_color(page, lv_color_hex(0x101316), 0);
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
    title = lv_label_create(page);
    lv_obj_set_style_text_font(title, small ? &lv_font_montserrat_14
                                            : &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(title, lv_palette_lighten(LV_PALETTE_BLUE, 2),
                                0);
    lv_label_set_text(title, small ? "ESP32Klipper" : "ESP32Klipper starting");
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 0, 0);
    lines = lv_label_create(page);
    lv_label_set_recolor(lines, true);
    lv_obj_set_width(lines, lv_pct(100));
    lv_label_set_long_mode(lines, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(lines, small ? 0 : 4, 0);
    lv_obj_align(lines, LV_ALIGN_TOP_LEFT, 0, small ? 18 : 34);
    lv_label_set_text(lines, "");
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
    lv_obj_del_async(page);
    page = nullptr;
    // The timer stays: it still runs what post() sends
}

void
reset_holding(float fraction)
{
    if (!page)
        return;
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
