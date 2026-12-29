// The printer object (see printer.hpp).
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "klippy/printer.hpp"
#include "printer_internal.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdlib>
#include <cstdio>
#include <set>
#include <thread>

#include "klippy_lite/platform.hpp"

namespace kl {

static constexpr double PRIMING_CMD_TIME = 0.100;

/****************************************************************
 * Status objects for templates ("printer" in G-code macros)
 ****************************************************************/

JValue
Printer::status_object(const std::string &name)
{
    // The full objects (status.cpp) first; the rest below
    JValue more;
    if (status_more(name, &more))
        return more;
    auto list3 = [](const double *p, double e) {
        return JValue::make_list({JValue::number(p[0]), JValue::number(p[1]),
                                  JValue::number(p[2]), JValue::number(e)});
    };
    if (name == "toolhead" && toolhead_) {
        JValue d = JValue::make_dict();
        const double *c = toolhead_->commanded_pos();
        d.dict->set("position", list3(c, 0.));
        std::string homed;
        for (int i = 0; i < 3; i++)
            if (limits_[i][0] <= limits_[i][1])
                homed += (char)('x' + i);
        d.dict->set("homed_axes", JValue::str(homed));
        d.dict->set("axis_minimum", list3(axes_min_, 0.));
        d.dict->set("axis_maximum", list3(axes_max_, 0.));
        d.dict->set("max_velocity", JValue::number(toolhead_->max_velocity));
        d.dict->set("max_accel", JValue::number(toolhead_->max_accel));
        d.dict->set("square_corner_velocity",
                    JValue::number(toolhead_->square_corner_velocity));
        d.dict->set("print_time", JValue::number(toolhead_->print_time()));
        return d;
    }
    if (name == "gcode_move") {
        JValue d = JValue::make_dict();
        double gp[3];
        for (int i = 0; i < 3; i++)
            gp[i] = gm_.last_position[i] - gm_.base_position[i];
        d.dict->set("position", list3(gm_.last_position, gm_.last_position[3]));
        d.dict->set("gcode_position", list3(gp, 0.));
        d.dict->set("absolute_coordinates", JValue::boolean(gm_.absolute_coord));
        d.dict->set("absolute_extrude", JValue::boolean(gm_.absolute_extrude));
        d.dict->set("speed_factor", JValue::number(gm_.speed_factor * 60.));
        d.dict->set("speed", JValue::number(gm_.speed / gm_.speed_factor));
        return d;
    }
    for (auto &s : servos_)
        if (name == "servo " + s->name) {
            // PrinterServo.get_status()
            JValue d = JValue::make_dict();
            d.dict->set("value", JValue::number(s->pin->last_value));
            return d;
        }
    for (auto &f : fans_)
        if (name == f->name) {
            // Fan.get_status() (no tachometer: rpm None)
            JValue d = JValue::make_dict();
            d.dict->set("speed", JValue::number(f->last_req_value));
            d.dict->set("rpm", JValue::none());
            return d;
        }
    for (auto &op : output_pins_) {
        if (name == "pwm_tool " + op->name || name == "output_pin " + op->name) {
            JValue d = JValue::make_dict();
            d.dict->set("value", JValue::number(op->last_value));
            return d;
        }
    }
    if (name.compare(0, 12, "gcode_macro ") == 0) {
        for (auto &m : macros_)
            if ("gcode_macro " + m->name == name) {
                JValue d = JValue::make_dict();
                *d.dict = m->variables;
                return d;
            }
    }
    return JValue::undefined(name);
}

/****************************************************************
 * Printer setup
 ****************************************************************/

Printer::Printer(const PrinterOptions &opt) : opt_(opt), mcu_("mcu")
{
    // gcode_move.py: a failed move leaves the G-code position where the
    // toolhead is
    gcode_.on_error = [this] { reset_last_position(); };
    gcode_.set_monitor([this](const std::string &m) {
        for (auto &l : response_listeners_)
            l(m);
        if (m.compare(0, 3, "!! ") == 0) {
            std::lock_guard<std::mutex> g(snapshot_lock_);
            last_error_ = m.substr(3);
            error_seq_++;
            timers_.update_timer(snapshot_timer_, TimerList::NOW);
        }
    });
    // Status copy for other tasks, 5 times per second
    snapshot_timer_ = timers_.register_timer([this](double eventtime) {
        publish_snapshot(eventtime);
        return eventtime + 0.2;
    }, TimerList::NOW);
    // Registered here, not in register_commands(): also after a
    // printer.cfg error, to restart once the file is fixed.  Klipper's
    // RESTART only reloads the host; here both restart the board, which
    // needs a fresh MCU too (the MCU accepts its configuration once).
    auto restart = [this](const char *name) {
        return [this, name](GCodeCommand &, std::string *err) {
            if (!restart_handler_) {
                *err = std::string(name) + " is not supported: reset the board";
                return false;
            }
            reset_mcu();
            restart_handler_();
            return true;
        };
    };
    gcode_.register_command("FIRMWARE_RESTART", restart("FIRMWARE_RESTART"),
                            "Restart firmware, host, and reload config");
    gcode_.register_command("RESTART", restart("RESTART"),
                            "Reload config file and restart host software");
    gcode_.register_command("SAVE_CONFIG",
                            [this](GCodeCommand &, std::string *err) {
                                return cmd_save_config(err);
                            }, "Overwrite config file and restart");
    // gcode.py: commands available before the config file is loaded
    gcode_.register_command("M110", [](GCodeCommand &, std::string *) {
        return true; // Set Current Line Number
    });
    gcode_.register_command("ECHO", [this](GCodeCommand &g, std::string *) {
        gcode_.respond_info(g.get_commandline());
        return true;
    });
    gcode_.register_command("STATUS", [this](GCodeCommand &, std::string *e) {
        if (is_ready()) {
            gcode_.respond_info("Klipper state: Ready");
            return true;
        }
        std::string msg = state_message();
        msg.erase(msg.find_last_not_of(" \t\r\n") + 1);
        *e = msg + "\nKlipper state: Not ready";
        return false;
    }, "Report the printer status");
    gcode_.register_command("HELP", [this](GCodeCommand &, std::string *) {
        std::string out;
        if (!is_ready())
            out += "Printer is not ready - not all commands available.\n";
        out += "Available extended commands:";
        auto cmds = gcode_.command_help();
        std::sort(cmds.begin(), cmds.end());
        for (const auto &c : cmds)
            if (!c.second.empty())
                out += fmt("\n%-10s: %s", c.first.c_str(), c.second.c_str());
        gcode_.respond_info(out);
        return true;
    }, "Report the list of available extended G-Code commands");
}

Printer::~Printer()
{
    disconnect();
}

double
Printer::monotonic() const
{
    return get_monotonic();
}

PrinterStepper *
Printer::lookup_stepper(const std::string &name)
{
    for (auto &s : steppers_)
        if (s->name == name)
            return s.get();
    return nullptr;
}

std::string
Printer::state_message() const
{
    if (!shutdown_msg_.empty())
        return "Shutdown: " + shutdown_msg_;
    if (mcu_.is_shutdown())
        return "MCU shutdown: " + mcu_.shutdown_msg();
    return ready_ ? "Printer is ready" : "Printer is not ready";
}

bool
Printer::load_config(const std::string &text, std::string *err,
                     const std::string &filename)
{
    debug_stage("load_config start");
    if (!config_.load(text, filename, config_fs_.get())) {
        *err = config_.error();
        return false;
    }
    debug_stage("printer.cfg parsed");
    autosave_ = config_.autosave();
    // [printer] (toolhead.py, kinematics)
    ConfigSection pc = config_.getsection("printer");
    if (!config_.has_section("printer")) {
        *err = "Section 'printer' not found";
        return false;
    }
    kinematics_ = pc.get("kinematics");
    if (kinematics_ != "corexy" && kinematics_ != "cartesian"
        && kinematics_ != "corexz" && kinematics_ != "hybrid_corexy") {
        *err = "Kinematics '" + kinematics_ + "' is not supported"
               " (corexy, cartesian, corexz, hybrid_corexy)";
        return false;
    }
    if (kinematics_ == "hybrid_corexy" && config_.has_section("dual_carriage")) {
        *err = "[dual_carriage] is not supported";
        return false;
    }
    ToolHeadConfig thc;
    thc.max_velocity = pc.getfloat("max_velocity", 0., NAN, NAN, 0.);
    if (!pc.has("max_velocity"))
        pc.get("max_velocity");
    thc.max_accel = pc.getfloat("max_accel", 0., NAN, NAN, 0.);
    if (!pc.has("max_accel"))
        pc.get("max_accel");
    thc.minimum_cruise_ratio = pc.getfloat("minimum_cruise_ratio", 0.5, 0.,
                                           NAN, NAN, 1.);
    thc.square_corner_velocity = pc.getfloat("square_corner_velocity", 5., 0.);
    thc.buffer_time_high = opt_.buffer_time_high;
    thc.lookahead_max_moves = opt_.lookahead_max_moves;
    max_z_velocity_ = pc.getfloat("max_z_velocity", thc.max_velocity, NAN,
                                  thc.max_velocity, 0.);
    max_z_accel_ = pc.getfloat("max_z_accel", thc.max_accel, NAN,
                               thc.max_accel, 0.);
    if (config_.has_error()) {
        *err = config_.error();
        return false;
    }
    mq_ = std::make_unique<MotionQueuing>(opt_.queuing);
    toolhead_ = std::make_unique<ToolHead>(*mq_, thc);

    // [duplicate_pin_override] (duplicate_pin_override.py), before any pin
    if (config_.has_section("duplicate_pin_override")) {
        ConfigSection dp = config_.getsection("duplicate_pin_override");
        std::string list = dp.get("pins");
        size_t pos = 0;
        while (pos <= list.size()) {
            size_t comma = list.find(',', pos);
            std::string item = list.substr(
                pos, comma == std::string::npos ? std::string::npos
                                                : comma - pos);
            pos = comma == std::string::npos ? list.size() + 1 : comma + 1;
            PinParams pp;
            if (item.find_first_not_of(" \t\r\n") == std::string::npos)
                continue;
            if (!parse_pin(item, false, false, &pp, err))
                return false;
            allow_multi_use_pins_.insert(pp.chip + ":" + pp.pin);
        }
    }
    // Steppers and kinematics
    const char *axes = "xyz";
    for (int i = 0; i < 3; i++) {
        std::string name = std::string("stepper_") + axes[i];
        if (!config_.has_section(name)) {
            *err = "Section '" + name + "' not found";
            return false;
        }
        if (!load_stepper(config_.getsection(name), axes[i], err))
            return false;
        PrinterStepper &s = *steppers_.back();
        axes_min_[i] = s.position_min;
        axes_max_[i] = s.position_max;
    }
    debug_stage("toolhead + steppers");
    std::set<std::string> handled = {"printer", "mcu", "stepper_x",
                                      "stepper_y", "stepper_z",
                                      "duplicate_pin_override"};
    // heaters.py load_config(): the sensor types (temperature_sensors.cfg,
    // [thermistor <name>], [adc_temperature <name>])
    if (!load_sensor_types(&handled, err))
        return false;
    if (!load_extruder(&handled, err))
        return false;
    // [mcu] (serial port is chosen by the caller)
    ConfigSection mc = config_.getsection("mcu");
    mcu_serial_ = mc.get("serial", "");
    // Strip a trailing comment ("uart:2:27:22    # CYD ...")
    mcu_serial_ = mcu_serial_.substr(0, mcu_serial_.find_first_of(" \t#;"));
    mcu_baud_ = (int)mc.getint("baud", 250000);
    mc.get("restart_method", "");
    for (const auto &name : config_.sections()) {
        if (name.compare(0, 9, "pwm_tool ") == 0
            || name.compare(0, 11, "output_pin ") == 0) {
            if (!load_output_pin(config_.getsection(name),
                                 name[0] == 'p', err))
                return false;
            handled.insert(name);
        } else if (name.compare(0, 8, "tmc2209 ") == 0
                   || name.compare(0, 8, "tmc2208 ") == 0) {
            std::string sname = name.substr(8);
            PrinterStepper *st = lookup_stepper(sname);
            if (!st || !config_.has_section(sname)) {
                *err = "Could not find config section '[" + sname
                       + "]' required by tmc driver";
                return false;
            }
            {
                // tmc_uart.py lookup_tmc_uart_bitbang(): shared uart pins
                ConfigSection ts = config_.getsection(name);
                PinParams rx, tx;
                if (!lookup_pin(ts.get("uart_pin"), false, true, "tmc_uart_rx",
                                &rx, err))
                    return false;
                if (ts.has("tx_pin")
                    && !lookup_pin(ts.get("tx_pin"), false, false,
                                   "tmc_uart_tx", &tx, err))
                    return false;
            }
            Tmc2209 *t = Tmc2209::create(config_.getsection(name),
                                         config_.getsection(sname), mcu_,
                                         tmc_buses_, tmc_bus_owned_, err);
            if (!t)
                return false;
            tmcs_.emplace_back(t);
            // tmc.py _handle_mcu_identify(): 100ns pulses, both edges
            if (st->step_pulse_duration < 0.)
                st->step_pulse_duration = .000000100;
            st->req_step_both_edge = true;
            handled.insert(name);
        } else if (name == "input_shaper") {
            if (!load_input_shaper(config_.getsection(name), err))
                return false;
            handled.insert(name);
        } else if (name == "heater_bed"
                   || name.compare(0, 15, "heater_generic ") == 0) {
            if (!load_heater_section(name, err))
                return false;
            handled.insert(name);
        } else if (name.compare(0, 11, "heater_fan ") == 0) {
            if (!load_heater_fan(name, err))
                return false;
            handled.insert(name);
        } else if (name.compare(0, 19, "temperature_sensor ") == 0) {
            if (!load_temperature_sensor(name, err))
                return false;
            handled.insert(name);
        }
    }
    // Klipper sets up the toolhead after the other sections: the enable
    // pins of the kinematic steppers, then the extruder (its heater, then
    // its stepper)
    set_section_order("stepper_x");
    for (PrinterStepper *s : kin_steppers())
        register_enable_pin_config(*s);
    if (!extruder_setup_heater(err))
        return false;
    if (extruder_ && extruder_->stepper)
        register_enable_pin_config(*extruder_->stepper);
    if (!heater_fans_lookup(err))
        return false;
    register_pid_calibrate();
    for (const auto &name : config_.sections()) {
        // [verify_heater <name>]: read by setup_heater()
        if (name.compare(0, 14, "verify_heater ") == 0) {
            if (!lookup_heater(name.substr(14))) {
                *err = "Unknown heater '" + name.substr(14) + "'";
                return false;
            }
            handled.insert(name);
        }
    }
    if (config_.has_error()) {
        *err = config_.error();
        return false;
    }
    debug_stage("tmc, output pins, input shaper");
    if (!setup_endstops(err))
        return false;
    if (!apply_input_shaper(err))
        return false;
    // Register stepper kinematics with the toolhead / motion queuing
    trapq *tq = toolhead_->get_trapq();
    for (PrinterStepper *s : kin_steppers()) {
        stepper_kinematics *sk = s->active_sk();
        itersolve_set_trapq(sk, tq, s->step_dist);
        s->motion_trapq = tq;
        syncemitter_set_stepper_kinematics(s->se, sk);
        mq_->add_stepper_kinematics(sk);
        toolhead_->add_stepper_kinematics(sk);
    }
    mq_->check_step_generation_scan_windows();
    setup_toolhead_hooks();
    register_commands();
    register_input_shaper_commands();
    if (!load_sdcard(&handled, err))
        return false;
    debug_stage("endstops, G-code commands");
    if (!load_macros(&handled, err))
        return false;
    if (!load_idle_timeout(&handled, err))
        return false;
    if (!load_delayed_gcode(&handled, err))
        return false;
    if (!load_gcode_arcs(&handled, err))
        return false;
    if (!load_firmware_retraction(&handled, err)
        || !load_exclude_object(&handled, err))
        return false;
    if (!load_fan(&handled, err))
        return false;
    if (!load_servos(&handled, err))
        return false;
    if (!load_force_move(&handled, err))
        return false;
    if (!load_display_status(&handled, err) || !load_respond(&handled, err))
        return false;
    debug_stage("gcode_macro, homing_override");
    for (auto &t : tmcs_)
        t->register_commands(gcode_, [this] {
            return toolhead_->get_last_move_time();
        });

    // Report what is not supported (yet)
    for (const auto &name : config_.sections())
        if (!handled.count(name))
            warnings_.push_back("section [" + name + "] is not supported yet");
    for (const auto &opt : config_.unused_options()) {
        std::string sec = opt.substr(1, opt.find(']') - 1);
        if (handled.count(sec))
            warnings_.push_back("option " + opt + " is not supported");
    }
    if (opt_.keep_config) {
        for (const auto &name : config_.sections()) {
            const auto *d = config_.section_data(name);
            std::vector<std::pair<std::string, std::string>> opts;
            if (d)
                for (const auto &kv : *d)
                    opts.emplace_back(kv.first, kv.second);
            config_copy_.emplace_back(name, std::move(opts));
        }
    }
    // The parsed config text is not needed any more (macros keep their
    // compiled templates); free it - mostly macro source on a plotter.
    config_ = ConfigFile();
    debug_stage("config text freed");
    return true;
}

void
Printer::set_section_order(const std::string &section)
{
    // The order of the MCU config callbacks (see Mcu::set_config_order()):
    // the sections in file order, the toolhead (steppers, extruder) last
    int order = 1 << 20;
    if (section.compare(0, 8, "stepper_") != 0 && section != "extruder") {
        const auto &names = config_.sections();
        auto it = std::find(names.begin(), names.end(), section);
        if (it != names.end())
            order = (int)(it - names.begin());
    }
    mcu_.set_config_order(order);
}

void
Printer::setup_toolhead_hooks()
{
    gcode_.clock = [this] { return monotonic(); };
    mq_->register_flush_callback(
        [this](double, double max_step_gen_time) {
            check_active(max_step_gen_time);
        }, false);
    toolhead_->estimated_print_time = [this] {
        return mcu_.estimated_print_time(monotonic());
    };
    toolhead_->check_move = [this](Move &m, std::string *err) {
        return check_move(m, err);
    };
    toolhead_->kin_set_position = [this](const double *pos) {
        // stepper.py MCU_stepper.set_position() of the kinematic steppers
        for (PrinterStepper *s : kin_steppers()) {
            int64_t mcu_pos = s->get_mcu_position();
            itersolve_set_position(s->active_sk(), pos[0], pos[1], pos[2]);
            s->mcu_position_offset = mcu_pos * s->step_dist
                - itersolve_get_commanded_pos(s->active_sk());
        }
    };
    mq_->estimated_print_time = [this] {
        return mcu_.estimated_print_time(monotonic());
    };
    mq_->pause = [this](double s) { pause(s); };
}

/****************************************************************
 * Connection
 ****************************************************************/

bool
Printer::connect(const std::string &port, int baud, std::string *err)
{
    if (!toolhead_) {
        *err = "No configuration loaded";
        return false;
    }
    mcu_.set_shutdown_callback([this](const std::string &msg) {
        ready_ = false;
        heaters_shutdown();
        fprintf(stderr, "Printer shutdown: %s\n", msg.c_str());
        fprintf(stderr, "%s", trace_dump().c_str());
    });
    if (!mcu_.connect(port, baud, err))
        return false;
    // mcu.py MCU._connect(): steppersync with the MCU's move queue
    int move_count = mcu_.move_count() - reserved_move_slots_;
    if (move_count <= 0) {
        *err = "Too few moves available on MCU";
        return false;
    }
    mq_->setup_mcu_movequeue(move_count, mcu_.mcu_freq(),
                             mcu_.serial().get_serialqueue());
    debug_stage("move queue setup");
    // stepper.py _query_mcu_position(): sync the step position offsets
    for (auto &s : steppers_)
        if (!sync_mcu_position(*s, err))
            return false;
    // tmc.py TMCCommandHelper._handle_connect()
    for (auto &t : tmcs_) {
        PrinterStepper *st = lookup_stepper(t->stepper_name());
        std::string log;
        t->handle_connect(st && st->step_both_edge, &log);
        if (!log.empty())
            warnings_.push_back(log);
    }
    debug_stage("TMC init");
    extruder_connect();
    shutdown_msg_.clear();
    ready_ = true;
    heaters_connect();
    idle_timeout_ready();
    delayed_gcode_ready();
    // Keep step flushing and clock sync going while this task waits for
    // MCU responses (queries, TMC register access)
    mcu_.serial().set_wait_hook([this] {
        double now = monotonic();
        mcu_.tick(now);
        if (ready_ && !mq_->drip_active() && !in_flush_) {
            in_flush_ = true;
            mq_->flush_handler(mcu_.estimated_print_time(now));
            in_flush_ = false;
        }
    });
    if (!tmcs_.empty()) {
        tmc_thread_stop_ = false;
        tmc_thread_ = std::thread([this] { tmc_check_thread(); });
    }
    return true;
}

bool
Printer::connect_file(const std::string &out_path,
                      const std::string &dict_path, std::string *err)
{
    if (!toolhead_) {
        *err = "No configuration loaded";
        return false;
    }
    if (!mcu_.connect_file(out_path, dict_path, err))
        return false;
    int move_count = mcu_.move_count() - reserved_move_slots_;
    mq_->setup_mcu_movequeue(move_count, mcu_.mcu_freq(),
                             mcu_.serial().get_serialqueue());
    // toolhead / motion_queuing: can_pause = False.  No position query
    // (stepper.py) and no TMC register access (tmc_uart.py) in batch mode.
    mq_->can_pause = false;
    gcode_.fileinput = true;
    extruder_connect();
    shutdown_msg_.clear();
    ready_ = true;
    heaters_connect();
    idle_timeout_ready();
    delayed_gcode_ready();
    return true;
}

void
Printer::finish_batch()
{
    // gcode.py request_restart(): "gcode:request_restart" (stepper_enable
    // motor_off), dwell 0.5 s, wait_moves()
    std::string err;
    double print_time = toolhead_->get_last_move_time();
    motor_off(&err);
    turn_off_all_heaters(); // PrinterHeaters.turn_off_all_heaters()
    fan_request_restart(print_time);
    toolhead_->dwell(0.500);
    wait_moves();
    batch_pass(); // the reactor runs the kicked flush timer once more
    fprintf(stderr, "Exiting (print time %.3fs)\n", toolhead_->print_time());
}

bool
Printer::tmc_init(std::string *err)
{
    // tmc.py _do_enable() for every driver (once until the motors are off)
    if (tmc_initialized_)
        return true;
    for (auto &t : tmcs_)
        if (!t->do_enable(err))
            return false;
    tmc_initialized_ = true;
    return true;
}

bool
Printer::tmc_prepare(std::string *err)
{
    // tmc.py sets a driver up in a reactor callback, while the moves go on.
    // Here the UART exchange (~0.5 s for three drivers) blocks the host
    // loop, so it must not fall between a command's print time and its
    // transmission: a SET_PIN queued just before (M106 in homing_override)
    // went out late -> "Timer too close".  So, the first time, send all
    // that is queued, set the drivers up, then start again from idle.
    // (Batch mode: no TMC access, and the output stays as Klipper's.)
    if (mcu_.is_fileoutput() || tmc_initialized_ || tmcs_.empty())
        return true;
    wait_moves();
    if (!is_ready()) {
        *err = state_message();
        return false;
    }
    return tmc_init(err);
}

void
Printer::batch_pass()
{
    std::vector<std::function<void()>> cbs;
    cbs.swap(batch_callbacks_);
    if (ready_ && mq_->flush_timer_active())
        mq_->flush_handler(0.);
    timers_.run(monotonic());
    for (auto &cb : cbs)
        if (ready_)
            cb();
}

void
Printer::invoke_shutdown(const std::string &msg)
{
    if (!ready_)
        return;
    ready_ = false;
    shutdown_msg_ = msg;
    heaters_shutdown();
    fprintf(stderr, "Printer shutdown: %s\n", msg.c_str());
    mcu_.emergency_stop();
}

void
Printer::tmc_check_thread()
{
    while (!tmc_thread_stop_) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        for (auto &t : tmcs_) {
            std::string err;
            if (!t->periodic_check(monotonic(), &err)) {
                std::lock_guard<std::mutex> g(tmc_error_lock_);
                tmc_error_msg_ = err;
                tmc_error_ = true;
            }
        }
    }
}

void
Printer::disconnect()
{
    tmc_thread_stop_ = true;
    if (tmc_thread_.joinable())
        tmc_thread_.join();
    ready_ = false;
    mcu_.disconnect();
}

bool
Printer::query_mcu_position(PrinterStepper &s, int64_t *pos, std::string *err)
{
    MsgParams p;
    if (!mcu_.serial().send_with_response(
            "stepper_get_position oid=" + std::to_string(s.oid),
            "stepper_position", &p, err, s.oid))
        return false;
    *pos = p.get("pos");
    return true;
}

/****************************************************************
 * Host loop
 ****************************************************************/

void
Printer::service()
{
    double now = monotonic();
    // Long gaps between services: nothing was flushed meanwhile
    if (last_service_ > 0. && now - last_service_ > 0.030)
        trace("gap", now - last_service_,
              mcu_.estimated_print_time(now),
              toolhead_ ? toolhead_->print_time() : 0.);
    last_service_ = now;
    mcu_.tick(now);
    if (!in_flush_)
        timers_.run(now);
    run_calls();
    double t1 = monotonic();
    stats_.tick_s += t1 - now;
    if (!ready_ || !toolhead_ || in_flush_)
        return;
    if (!mq_->drip_active()) {
        in_flush_ = true;
        mq_->flush_handler(mcu_.estimated_print_time(now));
        in_flush_ = false;
        stats_.flush_s += monotonic() - t1;
    }
    // TMC drivers: init on motor enable (a reactor callback in tmc.py,
    // so also while a homing move drips), then periodic error checks
    if (tmc_enable_pending_) {
        tmc_enable_pending_ = false;
        std::string err;
        if (!tmc_init(&err)) {
            invoke_shutdown(err);
            return;
        }
    }
    if (mq_->drip_active())
        return;
    if (tmc_error_) {
        std::string msg;
        {
            std::lock_guard<std::mutex> g(tmc_error_lock_);
            msg = tmc_error_msg_;
        }
        tmc_error_ = false;
        invoke_shutdown(msg);
        return;
    }
    // toolhead._priming_handler(): start moving when input pauses, and at
    // the latest PRIMING_CMD_TIME after the first waiting move (toolhead.py
    // arms its priming timer once, on entering "Priming").  Waiting only
    // for a pause starved the MCU when the input is steady but slower than
    // the motion (fast plotting of short segments): the moves were held
    // until the queue had run dry -> "Timer too close".
    // (Batch mode: Klipper's priming timer runs in real time; here the
    // lookahead is left to fill so that runs are repeatable)
    if (!toolhead_->lookahead_empty() && !toolhead_->in_main_state()
        && !mcu_.is_fileoutput()) {
        if (priming_start_ < 0.)
            priming_start_ = now;
        if (now - last_move_submit_ > PRIMING_CMD_TIME
            || now - priming_start_ > PRIMING_CMD_TIME) {
            trace("prime", now - priming_start_, now - last_move_submit_,
                  (double)toolhead_->lookahead_size());
            toolhead_->flush_lookahead(true);
            priming_start_ = -1.;
        }
    } else {
        priming_start_ = -1.;
    }
}

void
Printer::publish_snapshot(double now)
{
    PrinterSnapshot s;
    s.ready = is_ready();
    s.state_message = state_message();
    s.print = print_stats();
    SdcardInfo sd = sdcard_status();
    s.progress = sd.progress;
    s.sd_active = sd.is_active;
    if (toolhead_) {
        const double *c = toolhead_->commanded_pos();
        for (int i = 0; i < 4; i++)
            s.live_pos[i] = c[i];
        // motion_report.get_trapq_position()
        if (ready_) {
            pull_move m;
            double pt = mcu_.estimated_print_time(now);
            if (trapq_extract_old(toolhead_->get_trapq(), &m, 1, 0., pt)) {
                double rel = pt - m.print_time;
                double mt = std::max(0., std::min(m.move_t, rel));
                double dist = (m.start_v + .5 * m.accel * mt) * mt;
                s.live_pos[0] = m.start_x + m.x_r * dist;
                s.live_pos[1] = m.start_y + m.y_r * dist;
                s.live_pos[2] = m.start_z + m.z_r * dist;
                if (rel >= 0. && rel <= m.move_t)
                    s.live_velocity = m.start_v + m.accel * mt;
            }
            if (extruder_ && trapq_extract_old(extruder_->tq, &m, 1, 0., pt)) {
                double rel = pt - m.print_time;
                double mt = std::max(0., std::min(m.move_t, rel));
                s.live_pos[3] = m.start_x
                                + m.x_r * (m.start_v + .5 * m.accel * mt) * mt;
                if (rel >= 0. && rel <= m.move_t)
                    s.live_extruder_velocity = m.start_v + m.accel * mt;
            }
        }
    }
    for (int i = 0; i < 3; i++) {
        s.gcode_pos[i] = gm_.last_position[i] - gm_.base_position[i];
        s.axis_min[i] = axes_min_[i];
        s.axis_max[i] = axes_max_[i];
        if (limits_[i][0] <= limits_[i][1])
            s.homed_axes += (char)('x' + i);
    }
    if (!output_pins_.empty()) {
        s.pen_pin = output_pins_[0]->name;
        s.pen_value = output_pins_[0]->last_value;
    }
    for (auto &m : macros_) {
        if (m->alias != "_BUTTON")
            continue;
        for (const auto &kv : m->variables.items) {
            const std::string &k = kv.first;
            if (k.size() > 5 && k.compare(k.size() - 5, 5, "_file") == 0
                && kv.second.t == JValue::T::Str)
                s.button_files.emplace_back(k.substr(0, k.size() - 5),
                                            kv.second.s);
        }
    }
    s.speed_factor = gm_.speed_factor * 6000.;
    s.busy = running_cmd_;
    {
        std::lock_guard<std::mutex> g(pending_lock_);
        s.queued = pending_.size();
    }
    std::lock_guard<std::mutex> g(snapshot_lock_);
    s.last_error = last_error_;
    s.error_seq = error_seq_;
    s.seq = snapshot_.seq + 1;
    snapshot_ = std::move(s);
}

bool
Printer::reset_mcu()
{
    return mcu_.reset();
}

PrinterSnapshot
Printer::snapshot()
{
    std::lock_guard<std::mutex> g(snapshot_lock_);
    return snapshot_;
}

void
Printer::throttle()
{
    // toolhead._check_pause(): don't run too far ahead of the MCU
    if (mcu_.is_fileoutput())
        return; // batch_pass() runs the timers
    for (;;) {
        service();
        double est = mcu_.estimated_print_time(monotonic());
        if (!ready_ || toolhead_->print_time() - est <= opt_.buffer_time_high)
            break;
        sleep_s(0.002);
    }
}

void
Printer::sleep_s(double s)
{
    double t0 = monotonic();
    std::this_thread::sleep_for(std::chrono::microseconds((int64_t)(s * 1e6)));
    stats_.wait_s += monotonic() - t0;
}

void
Printer::pause(double seconds)
{
    // reactor.pause(): other timers keep running, in particular the
    // background step flush (await_flush_time() before a drip move can wait
    // up to buffer_time_high while earlier moves still need their steps)
    if (mcu_.is_fileoutput())
        return; // batch mode never pauses
    double end = monotonic() + seconds;
    for (;;) {
        service();
        double now = monotonic();
        if (now >= end)
            return;
        double left = end - now;
        sleep_s(std::min(left, 0.002));
    }
}

void
Printer::wait_moves()
{
    toolhead_->flush_lookahead();
    if (mcu_.is_fileoutput())
        return; // can_pause = False
    while (ready_
           && toolhead_->print_time() >= mcu_.estimated_print_time(monotonic())) {
        service();
        sleep_s(0.005);
    }
}

} // namespace kl
