// Status objects for the API (klippy get_status() of the objects Mainsail
// reads), and calls into the klippy task from other tasks.
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "klippy/printer.hpp"
#include "printer_internal.hpp"

#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <map>
#include <memory>

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

namespace kl {

// ESP32 addition (system_stats.cpu): seconds since start, for working out
// how the load is split between the two cores.
//   steppers: {name: [gen core0, gen core1, flush core0, flush core1, calls]}
//     itersolve_generate_steps / stepcompress_flush in steppersync.c's
//     per-stepper threads (port/stepgen_prof.c)
//   cores: [idle core0, idle core1, run time since start]
//   tasks: {task name: run time} (tasks with the same name are summed)
JValue
Printer::cpu_stats() const
{
    JValue d = JValue::make_dict();
    JValue st = JValue::make_dict();
    for (auto &p : steppers_) {
        double g[2], f[2];
        uint32_t calls;
        if (!p->sc || !stepgen_prof_get(p->sc, g, f, &calls))
            continue;
        st.dict->set(p->name, JValue::make_list({JValue::number(g[0]), JValue::number(g[1]),
                                                 JValue::number(f[0]), JValue::number(f[1]),
                                                 JValue::number(calls)}));
    }
    d.dict->set("steppers", st);
#if defined(ESP_PLATFORM) && CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
    UBaseType_t n = uxTaskGetNumberOfTasks() + 4;
    std::unique_ptr<TaskStatus_t[]> ts(new TaskStatus_t[n]);
    configRUN_TIME_COUNTER_TYPE total = 0;
    n = uxTaskGetSystemState(ts.get(), n, &total);
    std::map<std::string, double> by_name;
    for (UBaseType_t i = 0; i < n; i++) {
        // Printable ASCII only: the JSON goes to a WebSocket text frame,
        // and a browser drops the connection on bad UTF-8
        std::string name;
        for (const char *c = ts[i].pcTaskName; *c && name.size() < 16; c++)
            name += *c >= 0x20 && *c < 0x7f ? *c : '?';
        by_name[name] += ts[i].ulRunTimeCounter * .000001;
    }
    JValue tasks = JValue::make_dict();
    for (auto &kv : by_name)
        tasks.dict->set(kv.first, JValue::number(kv.second));
    d.dict->set("tasks", tasks);
    d.dict->set("cores", JValue::make_list(
        {JValue::number(ulTaskGetIdleRunTimeCounterForCore(0) * .000001),
         JValue::number(ulTaskGetIdleRunTimeCounterForCore(1) * .000001),
         JValue::number(total * .000001)}));
#endif
    return d;
}

namespace {

const void *
this_thread_tag()
{
    static thread_local char tag;
    return &tag;
}

JValue
num(double v)
{
    return JValue::number(v);
}

JValue
list4(const double *p, double e)
{
    return JValue::make_list({num(p[0]), num(p[1]), num(p[2]), num(e)});
}

JValue
list3(const double *p)
{
    return JValue::make_list({num(p[0]), num(p[1]), num(p[2])});
}

// configfile "settings": options parsed like Klipper does for the types it
// knows (numbers and booleans); everything else stays a string
JValue
setting_value(const std::string &raw)
{
    if (raw.empty())
        return JValue::str(raw);
    char *end = nullptr;
    double d = strtod(raw.c_str(), &end);
    if (end && *end == '\0') {
        bool integral = raw.find_first_of(".eE") == std::string::npos;
        return integral ? JValue::integer((int64_t)d) : JValue::number(d);
    }
    if (raw == "True" || raw == "true")
        return JValue::boolean(true);
    if (raw == "False" || raw == "false")
        return JValue::boolean(false);
    return JValue::str(raw);
}

} // namespace

/****************************************************************
 * Calls from other tasks
 ****************************************************************/

struct Printer::KlippyCall {
    std::function<void()> fn;
    std::mutex lock;
    std::condition_variable cv;
    bool started = false;   // klippy took it (it will run to the end)
    bool cancelled = false; // the caller gave up before klippy took it
    bool done = false;
};

bool
Printer::run_on_klippy(std::function<void()> fn, double timeout)
{
    if (this_thread_tag() == klippy_thread_ || !klippy_thread_) {
        fn();
        return true;
    }
    auto c = std::make_shared<KlippyCall>();
    c->fn = std::move(fn);
    {
        std::lock_guard<std::mutex> g(calls_lock_);
        calls_.push_back(c);
    }
    std::unique_lock<std::mutex> g(c->lock);
    if (c->cv.wait_for(g, std::chrono::duration<double>(timeout),
                       [&] { return c->done; }))
        return true;
    // Timed out.  fn usually refers to the caller's locals, so it must not
    // run after we return: drop it if klippy has not taken it yet, else
    // wait for it to finish.
    if (!c->started) {
        c->cancelled = true;
        return false;
    }
    c->cv.wait(g, [&] { return c->done; });
    return true;
}

void
Printer::run_calls()
{
    klippy_thread_ = this_thread_tag();
    for (;;) {
        std::shared_ptr<KlippyCall> c;
        {
            std::lock_guard<std::mutex> g(calls_lock_);
            if (calls_.empty())
                return;
            c = calls_.front();
            calls_.pop_front();
        }
        {
            std::lock_guard<std::mutex> g(c->lock);
            if (c->cancelled)
                continue;
            c->started = true;
        }
        c->fn();
        {
            std::lock_guard<std::mutex> g(c->lock);
            c->done = true;
        }
        c->cv.notify_all();
    }
}

/****************************************************************
 * Status objects
 ****************************************************************/

std::string
Printer::klippy_state() const
{
    if (!shutdown_msg_.empty() || mcu_.is_shutdown())
        return "shutdown";
    return ready_ ? "ready" : "startup";
}

std::vector<std::string>
Printer::object_names()
{
    std::vector<std::string> n = {
        "webhooks",      "configfile",   "gcode",        "toolhead",
        "gcode_move",    "motion_report", "idle_timeout", "system_stats",
        "stepper_enable"};
    if (pstats_)
        n.push_back("print_stats");
    if (sd_)
        n.push_back("virtual_sdcard");
    if (has_pause_resume_)
        n.push_back("pause_resume");
    if (display_)
        n.push_back("display_status");
    if (retraction_)
        n.push_back("firmware_retraction");
    if (exclude_)
        n.push_back("exclude_object");
    for (auto &f : fans_)
        n.push_back(f->name);
    if (extruder_)
        n.push_back("extruder");
    if (heaters_commands_)
        n.push_back("heaters");
    for (auto &h : heaters_)
        if (h->name != "extruder")
            n.push_back(h->name);
    for (auto &t : temp_sensors_)
        n.push_back(t->name);
    for (auto &s : servos_)
        n.push_back("servo " + s->name);
    for (auto &op : output_pins_)
        n.push_back((op->pwm_tool ? "pwm_tool " : "output_pin ") + op->name);
    for (auto &t : tmcs_)
        n.push_back(t->kind() + " " + t->stepper_name());
    for (auto &m : macros_)
        n.push_back("gcode_macro " + m->name);
    return n;
}

bool
Printer::status_more(const std::string &name, JValue *out)
{
    JValue d = JValue::make_dict();
    JDict &o = *d.dict;
    if (name == "webhooks") {
        std::string st = klippy_state();
        o.set("state", JValue::str(st));
        std::string msg = st == "ready" ? "Printer is ready" : state_message();
        o.set("state_message", JValue::str(msg));
    } else if (name == "configfile") {
        JValue cfg = JValue::make_dict(), set = JValue::make_dict();
        for (const auto &sec : config_copy_) {
            JValue c = JValue::make_dict(), st = JValue::make_dict();
            for (const auto &kv : sec.second) {
                c.dict->set(kv.first, JValue::str(kv.second));
                st.dict->set(kv.first, setting_value(kv.second));
            }
            cfg.dict->set(sec.first, c);
            // Klipper lowercases section names in settings
            std::string lname = sec.first;
            for (auto &ch : lname)
                ch = (char)tolower((unsigned char)ch);
            set.dict->set(lname, st);
        }
        o.set("config", cfg);
        o.set("settings", set);
        o.set("save_config_pending", JValue::boolean(save_config_pending_));
        o.set("save_config_pending_items",
              save_pending_.dict ? save_pending_ : JValue::make_dict());
        JList w;
        for (const auto &s : warnings_) {
            JValue e = JValue::make_dict();
            e.dict->set("type", JValue::str("deprecated_option"));
            e.dict->set("message", JValue::str(s));
            w.push_back(e);
        }
        o.set("warnings", JValue::make_list(w));
    } else if (name == "gcode") {
        JValue cmds = JValue::make_dict();
        for (const auto &c : gcode_.command_help()) {
            JValue h = JValue::make_dict();
            if (!c.second.empty())
                h.dict->set("help", JValue::str(c.second));
            cmds.dict->set(c.first, h);
        }
        o.set("commands", cmds);
    } else if (name == "toolhead" && toolhead_) {
        const double *c = toolhead_->commanded_pos();
        o.set("position", list4(c, c[3]));
        std::string homed;
        for (int i = 0; i < 3; i++)
            if (limits_[i][0] <= limits_[i][1])
                homed += (char)('x' + i);
        o.set("homed_axes", JValue::str(homed));
        o.set("axis_minimum", list4(axes_min_, 0.));
        o.set("axis_maximum", list4(axes_max_, 0.));
        o.set("max_velocity", num(toolhead_->max_velocity));
        o.set("max_accel", num(toolhead_->max_accel));
        o.set("minimum_cruise_ratio", num(toolhead_->min_cruise_ratio));
        o.set("square_corner_velocity",
              num(toolhead_->square_corner_velocity));
        o.set("print_time", num(toolhead_->print_time()));
        o.set("estimated_print_time",
              num(ready_ ? mcu_.estimated_print_time(monotonic()) : 0.));
        o.set("stalls", JValue::integer((int64_t)toolhead_->runouts()));
        o.set("extruder", JValue::str(extruder_ ? "extruder" : ""));
    } else if (name == "extruder" && extruder_) {
        // PrinterExtruder.get_status(): the heater's status, can_extrude
        JValue hs = heater_status(*extruder_->heater);
        for (const char *k : {"temperature", "target", "power"})
            o.set(k, *hs.dict->find(k));
        bool can_extrude;
        {
            std::lock_guard<std::mutex> g(extruder_->heater->lock);
            can_extrude = extruder_->heater->can_extrude;
        }
        o.set("can_extrude", JValue::boolean(can_extrude));
        if (extruder_->stepper) {
            o.set("pressure_advance", num(extruder_->pressure_advance));
            o.set("smooth_time",
                  num(extruder_->pressure_advance_smooth_time));
            o.set("motion_queue",
                  extruder_->motion_queue.empty()
                      ? JValue::none()
                      : JValue::str(extruder_->motion_queue));
        }
    } else if (name == "heaters" && heaters_commands_) {
        // PrinterHeaters.get_status()
        JValue h = JValue::make_list({}), se = JValue::make_list({});
        for (const auto &n : available_heaters_)
            h.list->push_back(JValue::str(n));
        for (const auto &n : available_sensors_)
            se.list->push_back(JValue::str(n));
        o.set("available_heaters", h);
        o.set("available_sensors", se);
        o.set("available_monitors", JValue::make_list({}));
    } else if (name.compare(0, 19, "temperature_sensor ") == 0
               && [&] {
                      for (auto &t : temp_sensors_)
                          if (t->name == name) {
                              // PrinterSensorGeneric.get_status()
                              std::lock_guard<std::mutex> g(t->lock);
                              auto r2 = [](double v) {
                                  return JValue::number(
                                      std::round(v * 100.) / 100.);
                              };
                              o.set("temperature", r2(t->last_temp));
                              o.set("measured_min_temp", r2(t->measured_min));
                              o.set("measured_max_temp", r2(t->measured_max));
                              return true;
                          }
                      return false;
                  }()) {
    } else if ((name == "heater_bed"
                || name.compare(0, 15, "heater_generic ") == 0)
               && [&] {
                      for (auto &h : heaters_)
                          if (h->name == name) {
                              d = heater_status(*h);
                              return true;
                          }
                      return false;
                  }()) {
    } else if (name == "gcode_move") {
        double gp[4];
        gcode_position(gp);
        o.set("speed_factor", num(gm_.speed_factor * 60.));
        o.set("speed", num(gm_.speed / gm_.speed_factor));
        o.set("extrude_factor", num(gm_.extrude_factor));
        o.set("absolute_coordinates", JValue::boolean(gm_.absolute_coord));
        o.set("absolute_extrude", JValue::boolean(gm_.absolute_extrude));
        o.set("homing_origin", list4(gm_.homing_position, gm_.homing_position[3]));
        o.set("position", list4(gm_.last_position, gm_.last_position[3]));
        o.set("gcode_position", list4(gp, gp[3]));
    } else if (name == "firmware_retraction" && retraction_) {
        o.set("retract_length", num(retraction_->retract_length));
        o.set("retract_speed", num(retraction_->retract_speed));
        o.set("unretract_extra_length",
              num(retraction_->unretract_extra_length));
        o.set("unretract_speed", num(retraction_->unretract_speed));
    } else if (name == "exclude_object" && exclude_) {
        JList ex;
        for (const auto &n : exclude_->excluded)
            ex.push_back(JValue::str(n));
        o.set("objects", exclude_->objects);
        o.set("excluded_objects", JValue::make_list(std::move(ex)));
        o.set("current_object", exclude_->has_current
                                    ? JValue::str(exclude_->current)
                                    : JValue::none());
    } else if (name == "motion_report") {
        PrinterSnapshot s = snapshot();
        o.set("live_position", list4(s.live_pos, s.live_pos[3]));
        o.set("live_velocity", num(s.live_velocity));
        o.set("live_extruder_velocity", num(s.live_extruder_velocity));
        JList st;
        for (auto &p : steppers_)
            st.push_back(JValue::str(p->name));
        o.set("steppers", JValue::make_list(st));
        o.set("trapq", JValue::make_list({JValue::str("toolhead")}));
    } else if (name == "idle_timeout") {
        *out = idle_timeout_status(monotonic());
        return true;
    } else if (name == "system_stats") {
        o.set("sysload", num(0.));
        o.set("cputime", num(monotonic()));
        o.set("memavail", JValue::integer(0));
        // ESP32 addition: klippy task time by kind (seconds since start),
        // to measure how much of the CPU step generation takes
        o.set("stepgen_time", num(stats_.flush_s));
        o.set("move_time", num(stats_.move_s));
        o.set("render_time", num(stats_.render_s));
        o.set("wait_time", num(stats_.wait_s));
        o.set("cpu", cpu_stats());
    } else if (name == "stepper_enable") {
        JValue st = JValue::make_dict();
        for (auto &p : steppers_)
            st.dict->set(p->name, JValue::boolean(p->enabled));
        o.set("steppers", st);
    } else if (name == "print_stats" && pstats_) {
        PrintStatsInfo ps = print_stats();
        o.set("filename", JValue::str(ps.filename));
        o.set("total_duration", num(ps.total_duration));
        o.set("print_duration", num(ps.print_duration));
        o.set("filament_used", num(0.));
        o.set("state", JValue::str(ps.state));
        o.set("message", JValue::str(ps.message));
        JValue info = JValue::make_dict();
        info.dict->set("total_layer", JValue::none());
        info.dict->set("current_layer", JValue::none());
        o.set("info", info);
    } else if (name == "virtual_sdcard" && sd_) {
        SdcardInfo s = sdcard_status();
        o.set("file_path", s.file_path.empty() ? JValue::none()
                                               : JValue::str(s.file_path));
        o.set("progress", num(s.progress));
        o.set("is_active", JValue::boolean(s.is_active));
        o.set("file_position", JValue::integer((int64_t)s.file_position));
        o.set("file_size", JValue::integer((int64_t)s.file_size));
    } else if (name == "pause_resume" && has_pause_resume_) {
        o.set("is_paused", JValue::boolean(is_paused_));
    } else if (name == "display_status" && display_) {
        *out = display_status_status(monotonic());
        return true;
    } else if (name.compare(0, 8, "tmc2209 ") == 0
               || name.compare(0, 8, "tmc2208 ") == 0) {
        Tmc2209 *t = nullptr;
        for (auto &x : tmcs_)
            if (x->kind() + " " + x->stepper_name() == name)
                t = x.get();
        if (!t)
            return false;
        o.set("mcu_phase_offset", JValue::none());
        o.set("phase_offset_position", JValue::none());
        o.set("run_current", num(t->run_current()));
        o.set("hold_current", num(t->hold_current()));
        o.set("temperature", JValue::none());
        o.set("drv_status", JValue::none());
    } else {
        return false;
    }
    *out = d;
    return true;
}

} // namespace kl
