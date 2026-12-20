// Heaters: extras/heaters.py (Heater with ControlBangBang / ControlPID,
// PrinterHeaters: M105, TURN_OFF_HEATERS, TEMPERATURE_WAIT,
// SET_HEATER_TEMPERATURE), extras/heater_bed.py (M140/M190),
// extras/heater_generic.py, extras/verify_heater.py (thermal runaway
// checks), extras/temperature_sensor.py, and the hotend heater of
// kinematics/extruder.py (M104/M109, min_extrude_temp).
//
// Safety as in Klipper: the heater PWM has max_duration 3 s, so the MCU
// turns the heater off by itself when the host stops sending updates
// (the ESP32 hangs, the link breaks); the host refreshes it with every
// temperature report (0.3 s).  The temperature reports come on the serial
// thread and the heater is controlled there (Klipper's background thread);
// the klippy task only sets targets and reads the state, under the
// heater's lock.  A heater is only driven while the klippy task is alive:
// a statistics timer extends verify_mainthread_time every second.
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "klippy/printer.hpp"
#include "printer_internal.hpp"

#include <algorithm>
#include <cmath>

namespace kl {
namespace {

constexpr double KELVIN_TO_CELSIUS = -273.15;
constexpr double MAX_HEAT_TIME = 3.0;
constexpr double PID_PARAM_BASE = 255.;
constexpr double MAX_MAINTHREAD_TIME = 5.0;
constexpr double QUELL_STALE_TIME = 7.0;
constexpr double MIN_PWM_CHANGE_RATIO = 0.05;
constexpr double PID_SETTLE_DELTA = 1.;
constexpr double PID_SETTLE_SLOPE = .1;
constexpr double TUNE_PID_DELTA = 2.5;

const char *const HINT_THERMAL =
    "\nSee the 'verify_heater' section in docs/Config_Reference.md\n"
    "for the parameters that control this check.\n";

// "%.1f" etc. as Python formats them
std::string
pyfmt1(double v)
{
    return fmt("%.1f", v);
}

} // namespace

/****************************************************************
 * Heater (serial thread, lock held)
 ****************************************************************/

void
Printer::Heater::set_pwm(Printer &p, double read_time, double value)
{
    if (target_temp <= 0. || read_time > verify_mainthread_time)
        value = 0.;
    if ((read_time < next_pwm_time || !last_pwm_value)
        && std::fabs(value - last_pwm_value) < min_pwm_change)
        // No significant change in value - can suppress update
        return;
    double pwm_time = read_time + pwm_delay;
    next_pwm_time = pwm_time + MAX_HEAT_TIME - (3. * pwm_delay + 0.001);
    last_pwm_value = value;
    // MCU_pwm.set_pwm()
    if (pin.invert)
        value = 1. - value;
    int64_t v = (int64_t)(std::max(0., std::min(1., value)) * pwm_max + 0.5);
    uint64_t clock = (uint64_t)p.mcu_.print_time_to_clock(pwm_time);
    const MsgFormat *f = p.mcu_.lookup_command(
        "queue_digital_out oid=%c clock=%u on_ticks=%u");
    std::vector<uint8_t> cmd;
    std::string err;
    if (f && cq && p.mcu_.parser().encode(*f, {pwm_oid,
                                               (int64_t)(clock & 0xffffffff),
                                               v}, &cmd, &err))
        p.mcu_.serial().raw_send(cmd, pwm_last_clock, clock, cq);
    pwm_last_clock = clock;
}

void
Printer::Heater::temperature_update(Printer &p, double read_time,
                                    double temp)
{
    // Heater.temperature_callback()
    double time_diff = read_time - last_temp_time;
    last_temp = temp;
    last_temp_time = read_time;
    if (autotune) {
        // ControlAutoTune.temperature_update()
        PidAutoTune &at = *autotune;
        auto alter_target = [this](double t) {
            // Heater.alter_target()
            if (t)
                t = std::max(min_temp, std::min(max_temp, t));
            target_temp = t;
        };
        // Check if the temperature has crossed the target and
        // enable/disable the heater if so.
        if (at.heating && temp >= target_temp) {
            at.heating = false;
            at.check_peaks();
            alter_target(at.calibrate_temp - TUNE_PID_DELTA);
        } else if (!at.heating && temp <= target_temp) {
            at.heating = true;
            at.check_peaks();
            alter_target(at.calibrate_temp);
        }
        // Check if this temperature is a peak and record it if so
        if (at.heating) {
            at.last_pwm = at.heater_max_power;
            set_pwm(p, read_time, at.heater_max_power);
            if (temp < at.peak) {
                at.peak = temp;
                at.peak_time = read_time;
            }
        } else {
            at.last_pwm = 0.;
            set_pwm(p, read_time, 0.);
            if (temp > at.peak) {
                at.peak = temp;
                at.peak_time = read_time;
            }
        }
    } else if (pid) {
        // ControlPID.temperature_update()
        double tdiff = read_time - prev_temp_time;
        // Calculate change of temperature
        double temp_diff = temp - prev_temp;
        double temp_deriv;
        if (tdiff >= min_deriv_time)
            temp_deriv = temp_diff / tdiff;
        else
            temp_deriv = (prev_temp_deriv * (min_deriv_time - tdiff)
                          + temp_diff) / min_deriv_time;
        // Calculate accumulated temperature "error"
        double temp_err = target_temp - temp;
        double temp_integ = prev_temp_integ + temp_err * tdiff;
        temp_integ = std::max(0., std::min(temp_integ_max, temp_integ));
        // Calculate output
        double co = Kp * temp_err + Ki * temp_integ - Kd * temp_deriv;
        double bounded_co = std::max(0., std::min(max_power, co));
        set_pwm(p, read_time, bounded_co);
        // Store state for next measurement
        prev_temp = temp;
        prev_temp_time = read_time;
        prev_temp_deriv = temp_deriv;
        if (co == bounded_co)
            prev_temp_integ = temp_integ;
    } else {
        // ControlBangBang.temperature_update()
        if (heating && temp >= target_temp + max_delta)
            heating = false;
        else if (!heating && temp <= target_temp - max_delta)
            heating = true;
        set_pwm(p, read_time, heating ? max_power : 0.);
    }
    double temp_diff = temp - smoothed_temp;
    double adj_time = std::min(time_diff * inv_smooth_time, 1.);
    smoothed_temp += temp_diff * adj_time;
    can_extrude = smoothed_temp >= min_extrude_temp;
}

bool
Printer::Heater::check_busy() const
{
    if (autotune)
        return autotune->busy();
    if (pid) {
        double temp_diff = target_temp - smoothed_temp;
        return std::fabs(temp_diff) > PID_SETTLE_DELTA
               || std::fabs(prev_temp_deriv) > PID_SETTLE_SLOPE;
    }
    return smoothed_temp < target_temp - max_delta;
}

/****************************************************************
 * Setup
 ****************************************************************/

Printer::Heater *
Printer::setup_heater(ConfigSection sec, const std::string &gcode_id,
                      std::string *err)
{
    // PrinterHeaters.setup_heater()
    std::string name = sec.get_name();
    std::string short_name = name.substr(name.rfind(' ') + 1);
    if (lookup_heater(short_name)) {
        *err = "Heater " + short_name + " already registered";
        return nullptr;
    }
    AdcSensor *sensor = setup_sensor(sec, err);
    if (!sensor)
        return nullptr;
    // Heater.__init__()
    auto h = std::make_unique<Heater>();
    h->name = name;
    h->short_name = short_name;
    h->sensor = sensor;
    h->min_temp = sec.getfloat("min_temp", 0., KELVIN_TO_CELSIUS);
    if (!sec.has("min_temp"))
        sec.get("min_temp");
    h->max_temp = sec.getfloat("max_temp", 0., NAN, NAN, h->min_temp);
    if (!sec.has("max_temp"))
        sec.get("max_temp");
    if (config_.has_error()) {
        *err = config_.error();
        return nullptr;
    }
    sensor->setup_minmax(h->min_temp, h->max_temp);
    Heater *hp = h.get();
    sensor->callback = [this, hp](double read_time, double temp) {
        std::lock_guard<std::mutex> g(hp->lock);
        hp->temperature_update(*this, read_time, temp);
    };
    h->pwm_delay = AdcSensor::kReportTime;
    // Setup temperature checks
    h->min_extrude_temp = sec.getfloat("min_extrude_temp", 170., h->min_temp,
                                       h->max_temp);
    // (or when outputting to a debug file: see heaters_connect())
    h->can_extrude = h->min_extrude_temp <= 0.;
    h->max_power = sec.getfloat("max_power", 1., NAN, 1., 0.);
    h->min_pwm_change = h->max_power * MIN_PWM_CHANGE_RATIO;
    h->smooth_time = sec.getfloat("smooth_time", 1., NAN, NAN, 0.);
    h->inv_smooth_time = 1. / h->smooth_time;
    // Setup control algorithm sub-class
    std::string control = sec.get("control");
    if (config_.has_error()) {
        *err = config_.error();
        return nullptr;
    }
    if (control == "watermark") {
        h->pid = false;
        h->max_delta = sec.getfloat("max_delta", 2.0, NAN, NAN, 0.);
    } else if (control == "pid") {
        h->pid = true;
        const char *names[] = {"pid_Kp", "pid_Ki", "pid_Kd"};
        double *vals[] = {&h->Kp, &h->Ki, &h->Kd};
        for (int i = 0; i < 3; i++) {
            *vals[i] = sec.getfloat(names[i]) / PID_PARAM_BASE;
            if (config_.has_error()) {
                *err = config_.error();
                return nullptr;
            }
        }
        h->min_deriv_time = h->smooth_time;
        h->temp_integ_max = 0.;
        if (h->Ki)
            h->temp_integ_max = h->max_power / h->Ki;
    } else {
        *err = "Choice '" + control + "' for option 'control' in section '"
               + name + "' is not a valid choice";
        return nullptr;
    }
    // Setup output heater pin: ppins.setup_pin('pwm', heater_pin)
    if (!lookup_pin(sec.get("heater_pin"), true, false, nullptr, &h->pin,
                    err))
        return nullptr;
    h->pwm_cycle_time = sec.getfloat("pwm_cycle_time", 0.100, NAN,
                                     h->pwm_delay, 0.);
    if (config_.has_error()) {
        *err = config_.error();
        return nullptr;
    }
    // MCU_pwm._build_config() (max_duration MAX_HEAT_TIME, start and
    // shutdown value 0 (1 when inverted))
    mcu_.register_config_callback([this, hp] {
        Heater &h = *hp;
        double start = h.pin.invert ? 1. : 0.;
        double pt = mcu_.estimated_print_time(monotonic());
        h.pwm_last_clock = mcu_.print_time_to_clock(pt + 0.200);
        int64_t cycle_ticks = mcu_.seconds_to_clock(h.pwm_cycle_time);
        int64_t mdur_ticks = mcu_.seconds_to_clock(MAX_HEAT_TIME);
        reserved_move_slots_++; // request_move_queue_slot()
        h.pwm_oid = mcu_.create_oid();
        mcu_.add_config_cmd(fmt("config_digital_out oid=%d pin=%s value=%d"
                                " default_value=%d max_duration=%lld",
                                h.pwm_oid, h.pin.pin.c_str(), start >= 1.,
                                start >= .5, (long long)mdur_ticks));
        mcu_.add_config_cmd(fmt("set_digital_out_pwm_cycle oid=%d"
                                " cycle_ticks=%lld", h.pwm_oid,
                                (long long)cycle_ticks));
        h.pwm_max = (double)cycle_ticks;
        int svalue = (int)(start * (double)cycle_ticks + 0.5);
        mcu_.add_config_cmd(fmt("queue_digital_out oid=%d clock=%lld"
                                " on_ticks=%d", h.pwm_oid,
                                (long long)h.pwm_last_clock, svalue), true);
    });
    // verify_heater.py HeaterCheck ([verify_heater <short name>])
    std::string vname = "verify_heater " + short_name;
    ConfigSection vs = config_.getsection(vname);
    h->hysteresis = vs.getfloat("hysteresis", 5., 0.);
    h->max_error = vs.getfloat("max_error", 120., 0.);
    h->heating_gain = vs.getfloat("heating_gain", 2., NAN, NAN, 0.);
    h->check_gain_time = vs.getfloat(
        "check_gain_time", short_name == "heater_bed" ? 60. : 20., 1.);
    h->goal_systime = TimerList::NEVER;
    if (config_.has_error()) {
        *err = config_.error();
        return nullptr;
    }
    register_heaters_commands();
    gcode_.register_mux_command(
        "SET_HEATER_TEMPERATURE", "HEATER", short_name,
        [this, hp](GCodeCommand &g, std::string *e) {
            double zero = 0., temp;
            if (!g.get_float("TARGET", &temp, e, &zero))
                return false;
            return set_temperature(*hp, temp, false, e);
        }, "Sets a heater temperature");
    // register_sensor()
    available_sensors_.push_back(name);
    gcode_.register_mux_command(
        "TEMPERATURE_WAIT", "SENSOR", name,
        [this, hp](GCodeCommand &g, std::string *e) {
            return cmd_temperature_wait(hp, nullptr, g, e);
        }, "Wait for a temperature on a sensor");
    std::string gid = gcode_id;
    if (gid.empty())
        gid = sec.get("gcode_id", "");
    if (!gid.empty()) {
        if (gcode_id_to_sensor_.count(gid)) {
            *err = "G-Code sensor id " + gid + " already registered";
            return nullptr;
        }
        gcode_id_to_sensor_[gid] = {hp, nullptr};
    }
    h->gcode_id = gid;
    available_heaters_.push_back(name);
    heaters_.push_back(std::move(h));
    return hp;
}

Printer::Heater *
Printer::lookup_heater(const std::string &short_name)
{
    for (auto &h : heaters_)
        if (h->short_name == short_name)
            return h.get();
    return nullptr;
}

bool
Printer::load_heater_section(const std::string &name, std::string *err)
{
    // heater_bed.py PrinterHeaterBed / heater_generic.py
    ConfigSection sec = config_.getsection(name);
    if (name == "heater_bed") {
        Heater *h = setup_heater(sec, "B", err);
        if (!h)
            return false;
        auto set = [this, h](GCodeCommand &g, std::string *e, bool wait) {
            // cmd_M140() / cmd_M190(): Set Bed Temperature (and Wait)
            double zero = 0., temp;
            if (!g.get_float("S", &temp, e, &zero))
                return false;
            return set_temperature(*h, temp, wait, e);
        };
        gcode_.register_command("M140", [set](GCodeCommand &g,
                                              std::string *e) {
            return set(g, e, false);
        });
        gcode_.register_command("M190", [set](GCodeCommand &g,
                                              std::string *e) {
            return set(g, e, true);
        });
        return true;
    }
    // [heater_generic <name>]: gcode_id from the config
    return setup_heater(sec, "", err) != nullptr;
}

bool
Printer::load_temperature_sensor(const std::string &name, std::string *err)
{
    // temperature_sensor.py PrinterSensorGeneric
    ConfigSection sec = config_.getsection(name);
    AdcSensor *sensor = setup_sensor(sec, err);
    if (!sensor)
        return false;
    auto t = std::make_unique<TempSensor>();
    t->name = name;
    t->sensor = sensor;
    t->min_temp = sec.getfloat("min_temp", KELVIN_TO_CELSIUS,
                               KELVIN_TO_CELSIUS);
    t->max_temp = sec.getfloat("max_temp", 99999999.9, NAN, NAN, t->min_temp);
    if (config_.has_error()) {
        *err = config_.error();
        return false;
    }
    sensor->setup_minmax(t->min_temp, t->max_temp);
    TempSensor *tp = t.get();
    sensor->callback = [tp](double, double temp) {
        std::lock_guard<std::mutex> g(tp->lock);
        tp->last_temp = temp;
        if (temp) {
            tp->measured_min = std::min(tp->measured_min, temp);
            tp->measured_max = std::max(tp->measured_max, temp);
        }
    };
    register_heaters_commands();
    // pheaters.register_sensor(config, self)
    available_sensors_.push_back(name);
    gcode_.register_mux_command(
        "TEMPERATURE_WAIT", "SENSOR", name,
        [this, tp](GCodeCommand &g, std::string *e) {
            return cmd_temperature_wait(nullptr, tp, g, e);
        }, "Wait for a temperature on a sensor");
    std::string gid = sec.get("gcode_id", "");
    if (!gid.empty()) {
        if (gcode_id_to_sensor_.count(gid)) {
            *err = "G-Code sensor id " + gid + " already registered";
            return false;
        }
        gcode_id_to_sensor_[gid] = {nullptr, tp};
    }
    temp_sensors_.push_back(std::move(t));
    return true;
}

/****************************************************************
 * PrinterHeaters
 ****************************************************************/

void
Printer::register_heaters_commands()
{
    // PrinterHeaters.__init__() (loaded with the first heater or sensor)
    if (heaters_commands_)
        return;
    heaters_commands_ = true;
    gcode_.register_command("TURN_OFF_HEATERS",
                            [this](GCodeCommand &, std::string *) {
                                turn_off_all_heaters();
                                return true;
                            }, "Turn off all heaters");
    gcode_.register_command("M105", [this](GCodeCommand &, std::string *) {
        // Get Extruder Temperature.  gcmd.ack(msg): "ok <msg>" for a
        // line from the G-code input (batch mode here), else the message
        std::string msg = heaters_get_temp(monotonic());
        if (gcode_.fileinput && gcode_.depth() == 1)
            gcode_.respond_raw("ok " + msg);
        else
            gcode_.respond_raw(msg);
        return true;
    });
}

void
Printer::heater_get_temp(Heater &h, double eventtime, double *temp,
                         double *target)
{
    // Heater.get_temp()
    double est_print_time = mcu_.estimated_print_time(eventtime);
    double quell_time = est_print_time - QUELL_STALE_TIME;
    std::lock_guard<std::mutex> g(h.lock);
    *target = h.target_temp;
    *temp = h.last_temp_time < quell_time ? 0. : h.smoothed_temp;
}

std::string
Printer::heaters_get_temp(double eventtime)
{
    // PrinterHeaters._get_temp(): "Tn:XXX /YYY B:XXX /YYY"
    std::string out;
    if (ready_) {
        for (auto &kv : gcode_id_to_sensor_) {
            double cur = 0., target = 0.;
            if (kv.second.first) {
                heater_get_temp(*kv.second.first, eventtime, &cur, &target);
            } else {
                std::lock_guard<std::mutex> g(kv.second.second->lock);
                cur = kv.second.second->last_temp;
            }
            if (!out.empty())
                out += ' ';
            out += kv.first + ":" + pyfmt1(cur) + " /" + pyfmt1(target);
        }
    }
    return out.empty() ? "T:0" : out;
}

void
Printer::turn_off_all_heaters()
{
    for (auto &h : heaters_) {
        std::lock_guard<std::mutex> g(h->lock);
        h->target_temp = 0.;
    }
}

bool
Printer::heater_set_temp(Heater &h, double degrees, std::string *err)
{
    // Heater.set_temp()
    if (degrees && (degrees < h.min_temp || degrees > h.max_temp)) {
        *err = "Requested temperature (" + pyfmt1(degrees)
               + ") out of range (" + pyfmt1(h.min_temp) + ":"
               + pyfmt1(h.max_temp) + ")";
        return false;
    }
    std::lock_guard<std::mutex> g(h.lock);
    h.target_temp = degrees;
    return true;
}

bool
Printer::set_temperature(Heater &h, double temp, bool wait, std::string *err)
{
    // PrinterHeaters.set_temperature()
    toolhead_->register_lookahead_callback([](double) {});
    if (!heater_set_temp(h, temp, err))
        return false;
    if (!wait || !temp)
        return true;
    // _wait_for_temperature(): report M105 temperatures every second
    if (mcu_.is_fileoutput())
        return true;
    double eventtime = monotonic();
    for (;;) {
        if (!shutdown_msg_.empty() || mcu_.is_shutdown())
            return true;
        bool busy;
        {
            std::lock_guard<std::mutex> g(h.lock);
            busy = h.check_busy();
        }
        if (!busy)
            return true;
        gcode_.respond_raw(heaters_get_temp(eventtime));
        pause(std::max(0., eventtime + 1. - monotonic()));
        eventtime = monotonic();
    }
}

bool
Printer::cmd_temperature_wait(Heater *h, TempSensor *t, GCodeCommand &g,
                              std::string *err)
{
    // PrinterHeaters.cmd_TEMPERATURE_WAIT()
    double ninf = -INFINITY, inf = INFINITY, min_temp, max_temp;
    if (!g.get_float("MINIMUM", &min_temp, err, &ninf)
        || !g.get_float("MAXIMUM", &max_temp, err, &inf, NAN, NAN, min_temp))
        return false;
    if (min_temp == -INFINITY && max_temp == INFINITY) {
        *err = "Error on 'TEMPERATURE_WAIT': missing MINIMUM or MAXIMUM.";
        return false;
    }
    if (mcu_.is_fileoutput())
        return true;
    double eventtime = monotonic();
    while (shutdown_msg_.empty() && !mcu_.is_shutdown()) {
        double temp = 0., target = 0.;
        if (h) {
            heater_get_temp(*h, eventtime, &temp, &target);
        } else {
            std::lock_guard<std::mutex> lg(t->lock);
            temp = t->last_temp;
        }
        if (temp >= min_temp && temp <= max_temp)
            return true;
        gcode_.respond_raw(heaters_get_temp(eventtime));
        pause(std::max(0., eventtime + 1. - monotonic()));
        eventtime = monotonic();
    }
    return true;
}

/****************************************************************
 * Connect, statistics, shutdown
 ****************************************************************/

void
Printer::heaters_connect()
{
    if (heaters_.empty())
        return;
    heater_fans_ready();
    for (auto &h : heaters_) {
        if (!h->cq)
            h->cq = mcu_.serial().alloc_command_queue();
        // Heater.__init__(): is_fileoutput (known here, not when the
        // configuration is loaded)
        if (mcu_.is_fileoutput()) {
            std::lock_guard<std::mutex> g(h->lock);
            h->can_extrude = true;
        }
    }
    // statistics.py: stats() of every object once a second; Heater.stats()
    // lets the heaters be driven for MAX_MAINTHREAD_TIME more
    if (!heaters_stats_timer_)
        heaters_stats_timer_ = timers_.register_timer(
            [this](double eventtime) { return heaters_stats(eventtime); },
            TimerList::NOW);
    // verify_heater.py HeaterCheck.handle_connect(): not when outputting
    // to a debug file
    if (mcu_.is_fileoutput())
        return;
    for (auto &h : heaters_) {
        Heater *hp = h.get();
        if (!hp->check_timer)
            hp->check_timer = timers_.register_timer(
                [this, hp](double eventtime) {
                    return heater_check_event(*hp, eventtime);
                }, TimerList::NOW);
    }
}

double
Printer::heaters_stats(double eventtime)
{
    double est_print_time = mcu_.estimated_print_time(eventtime);
    bool shutdown = !shutdown_msg_.empty() || mcu_.is_shutdown();
    for (auto &h : heaters_) {
        std::lock_guard<std::mutex> g(h->lock);
        if (!shutdown)
            h->verify_mainthread_time = est_print_time + MAX_MAINTHREAD_TIME;
    }
    return eventtime + 1.;
}

void
Printer::heaters_shutdown()
{
    // Heater._handle_shutdown() (any thread); HeaterCheck.handle_shutdown()
    // is check_event() seeing the shutdown
    for (auto &h : heaters_) {
        std::lock_guard<std::mutex> g(h->lock);
        h->verify_mainthread_time = -999.;
    }
}

double
Printer::heater_check_event(Heater &h, double eventtime)
{
    // HeaterCheck.check_event()
    if (!shutdown_msg_.empty() || mcu_.is_shutdown())
        return TimerList::NEVER;
    double temp, target;
    heater_get_temp(h, eventtime, &temp, &target);
    if (temp >= target - h.hysteresis || target <= 0.) {
        // Temperature near target - reset checks
        h.approaching_target = h.starting_approach = false;
        if (temp <= target + h.hysteresis)
            h.error = 0.;
        h.last_target = target;
        return eventtime + 1.;
    }
    h.error += (target - h.hysteresis) - temp;
    if (!h.approaching_target) {
        if (target != h.last_target) {
            // Target changed - reset checks
            h.approaching_target = h.starting_approach = true;
            h.goal_temp = temp + h.heating_gain;
            h.goal_systime = eventtime + h.check_gain_time;
        } else if (h.error >= h.max_error) {
            // Failure due to inability to maintain target temperature
            invoke_shutdown("Heater " + h.short_name
                            + " not heating at expected rate" + HINT_THERMAL);
            return TimerList::NEVER;
        }
    } else if (temp >= h.goal_temp) {
        // Temperature approaching target - reset checks
        h.starting_approach = false;
        h.error = 0.;
        h.goal_temp = temp + h.heating_gain;
        h.goal_systime = eventtime + h.check_gain_time;
    } else if (eventtime >= h.goal_systime) {
        // Temperature is no longer approaching target
        h.approaching_target = false;
    } else if (h.starting_approach) {
        h.goal_temp = std::min(h.goal_temp, temp + h.heating_gain);
    }
    h.last_target = target;
    return eventtime + 1.;
}

JValue
Printer::heater_status(Heater &h)
{
    // Heater.get_status()
    double target, smoothed, pwm;
    {
        std::lock_guard<std::mutex> g(h.lock);
        target = h.target_temp;
        smoothed = h.smoothed_temp;
        pwm = h.last_pwm_value;
    }
    JValue d = JValue::make_dict();
    d.dict->set("temperature",
                JValue::number(std::round(smoothed * 100.) / 100.));
    d.dict->set("target", JValue::number(target));
    d.dict->set("power", JValue::number(pwm));
    return d;
}

/****************************************************************
 * PID_CALIBRATE (pid_calibrate.py)
 ****************************************************************/

void
PidAutoTune::check_peaks()
{
    peaks.emplace_back(peak_time, peak);
    peak = heating ? 9999999. : -9999999.;
}

void
PidAutoTune::calc_pid(size_t pos, double *Kp, double *Ki, double *Kd) const
{
    double temp_diff = peaks[pos].second - peaks[pos - 1].second;
    double time_diff = peaks[pos].first - peaks[pos - 2].first;
    // Use Astrom-Hagglund method to estimate Ku and Tu
    double amplitude = .5 * std::fabs(temp_diff);
    double power_amplitude = .5 * heater_max_power;
    double Ku = 4. * power_amplitude / (M_PI * amplitude);
    double Tu = time_diff;
    // Use Ziegler-Nichols method to generate PID parameters
    double Ti = 0.5 * Tu;
    double Td = 0.125 * Tu;
    *Kp = 0.6 * Ku * PID_PARAM_BASE;
    *Ki = *Kp / Ti;
    *Kd = *Kp * Td;
}

void
PidAutoTune::calc_final_pid(double *Kp, double *Ki, double *Kd) const
{
    std::vector<std::pair<double, size_t>> cycle_times;
    for (size_t pos = 4; pos < peaks.size(); pos++)
        cycle_times.emplace_back(peaks[pos].first - peaks[pos - 2].first, pos);
    std::sort(cycle_times.begin(), cycle_times.end());
    calc_pid(cycle_times[cycle_times.size() / 2].second, Kp, Ki, Kd);
}

void
Printer::register_pid_calibrate()
{
    // PIDCalibrate._handle_connect(): PID_CALIBRATE HEATER=<short name>
    for (auto &hp : heaters_) {
        Heater *h = hp.get();
        gcode_.register_mux_command(
            "PID_CALIBRATE", "HEATER", h->short_name,
            [this, h](GCodeCommand &g, std::string *e) {
                return cmd_pid_calibrate(*h, g, e);
            }, "Run PID calibration test");
    }
}

bool
Printer::cmd_pid_calibrate(Heater &h, GCodeCommand &g, std::string *err)
{
    // PIDCalibrate.cmd_PID_CALIBRATE()
    double target;
    int64_t zero = 0, write_file;
    if (!g.get_float("TARGET", &target, err)
        || !g.get_int("WRITE_FILE", &write_file, err, &zero))
        return false;
    toolhead_->get_last_move_time();
    PidAutoTune calibrate;
    calibrate.heater_max_power = h.max_power;
    calibrate.calibrate_temp = target;
    // heater.set_control(calibrate)
    auto set_control = [&h](PidAutoTune *at) {
        std::lock_guard<std::mutex> g(h.lock);
        h.autotune = at;
        h.target_temp = 0.;
    };
    set_control(&calibrate);
    bool ok = set_temperature(h, target, true, err);
    set_control(nullptr);
    if (!ok)
        return false;
    // (WRITE_FILE: Klipper writes the samples to /tmp/heattest.txt; there
    // is no such file here)
    if (calibrate.busy()) {
        *err = "pid_calibrate interrupted";
        return false;
    }
    // Log and report results
    double Kp, Ki, Kd;
    calibrate.calc_final_pid(&Kp, &Ki, &Kd);
    gcode_.respond_info(fmt("PID parameters: pid_Kp=%.3f pid_Ki=%.3f"
                            " pid_Kd=%.3f\n"
                            "The SAVE_CONFIG command will update the printer"
                            " config file\n"
                            "with these parameters and restart the printer.",
                            Kp, Ki, Kd));
    // Store results for SAVE_CONFIG
    config_set(h.name, "control", "pid");
    config_set(h.name, "pid_Kp", fmt("%.3f", Kp));
    config_set(h.name, "pid_Ki", fmt("%.3f", Ki));
    config_set(h.name, "pid_Kd", fmt("%.3f", Kd));
    return true;
}

} // namespace kl
