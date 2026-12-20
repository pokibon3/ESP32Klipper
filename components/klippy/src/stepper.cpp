// Steppers of the printer: pins.py, stepper.py (MCU_stepper and the
// [stepper_*] rail options) and stepper_enable.py.
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "klippy/printer.hpp"
#include "printer_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "klippy_lite/platform.hpp"

namespace kl {

// stepper.py parse_gear_ratio(): "gear_ratio: 80:20, 3:1" (getlists with
// seps (':', ','), count 2) -> the product of the ratios
static bool
parse_gear_ratio(ConfigSection &sec, double *out, std::string *err)
{
    *out = 1.;
    if (!sec.has("gear_ratio"))
        return true;
    std::string value = sec.get("gear_ratio");
    std::string where = "Option 'gear_ratio' in section '" + sec.get_name()
                        + "'";
    auto strip = [](const std::string &t) {
        size_t b = t.find_first_not_of(" \t\r\n");
        if (b == std::string::npos)
            return std::string();
        return t.substr(b, t.find_last_not_of(" \t\r\n") - b + 1);
    };
    auto parse_float = [](const std::string &t, double *v) {
        if (t.empty())
            return false;
        char *end;
        *v = strtod(t.c_str(), &end);
        return *end == '\0';
    };
    if (strip(value).empty())
        return true;
    size_t pos = 0;
    while (pos <= value.size()) {
        size_t comma = value.find(',', pos);
        std::string pair = strip(value.substr(pos, comma == std::string::npos
                                                        ? std::string::npos
                                                        : comma - pos));
        pos = comma == std::string::npos ? value.size() + 1 : comma + 1;
        if (pair.empty())
            continue; // getlists() skips empty items of the outer list
        std::vector<double> nums;
        size_t p = 0;
        while (p <= pair.size()) {
            size_t colon = pair.find(':', p);
            std::string part = strip(pair.substr(
                p, colon == std::string::npos ? std::string::npos
                                              : colon - p));
            p = colon == std::string::npos ? pair.size() + 1 : colon + 1;
            double v;
            if (!parse_float(part, &v)) {
                *err = "Unable to parse option 'gear_ratio' in section '"
                       + sec.get_name() + "'";
                return false;
            }
            nums.push_back(v);
        }
        if (nums.size() != 2) {
            *err = where + " must have 2 elements";
            return false;
        }
        *out *= nums[0] / nums[1];
    }
    return true;
}

static constexpr double MAX_STEPCOMPRESS_ERROR = 0.000025;
static constexpr double MIN_BOTH_EDGE_DURATION = 0.000000500;
static constexpr double MIN_OPTIMIZED_BOTH_EDGE_DURATION = 0.000000150;
static constexpr double DISABLE_STALL_TIME = 0.100;

/****************************************************************
 * pins.py
 ****************************************************************/

bool
parse_pin(const std::string &pin_desc, bool can_invert, bool can_pullup,
          PinParams *out, std::string *err)
{
    auto strip = [](std::string s) {
        size_t b = s.find_first_not_of(" \t"), e = s.find_last_not_of(" \t");
        return b == std::string::npos ? std::string() : s.substr(b, e - b + 1);
    };
    std::string desc = strip(pin_desc);
    *out = PinParams();
    if (can_pullup && !desc.empty() && (desc[0] == '^' || desc[0] == '~')) {
        out->pullup = desc[0] == '^' ? 1 : -1;
        desc = strip(desc.substr(1));
    }
    if (can_invert && !desc.empty() && desc[0] == '!') {
        out->invert = true;
        desc = strip(desc.substr(1));
    }
    size_t colon = desc.find(':');
    if (colon == std::string::npos) {
        out->pin = desc;
    } else {
        out->chip = strip(desc.substr(0, colon));
        out->pin = strip(desc.substr(colon + 1));
    }
    if (out->pin.empty() || out->pin.find_first_of("^~!: ") != std::string::npos) {
        if (err) {
            std::string fmtd = "Invalid pin description '" + pin_desc + "'\n"
                "Format is: [^~] [!] [chip_name:] pin_name";
            *err = fmtd;
        }
        return false;
    }
    return true;
}

bool
Printer::lookup_pin(const std::string &desc, bool can_invert, bool can_pullup,
                    const char *share_type, PinParams *out, std::string *err)
{
    // pins.py PrinterPins.lookup_pin()
    if (!parse_pin(desc, can_invert, can_pullup, out, err))
        return false;
    std::string share_name = out->chip + ":" + out->pin;
    std::string type = share_type ? share_type : "";
    auto it = active_pins_.find(share_name);
    if (it != active_pins_.end()) {
        if (allow_multi_use_pins_.count(share_name)) {
        } else if (type.empty() || type != it->second.share_type) {
            *err = "pin " + out->pin + " used multiple times in config";
            return false;
        } else if (out->invert != it->second.invert
                   || out->pullup != it->second.pullup) {
            *err = "Shared pin " + out->pin + " must have same polarity";
            return false;
        }
    }
    active_pins_[share_name] = {type, out->invert, out->pullup};
    return true;
}

/****************************************************************
 * PrinterStepper
 ****************************************************************/

int64_t
PrinterStepper::get_mcu_position() const
{
    double mcu_pos_dist = itersolve_get_commanded_pos(active_sk())
                          + mcu_position_offset;
    double mcu_pos = mcu_pos_dist / step_dist;
    return mcu_pos >= 0. ? (int64_t)(mcu_pos + .5) : (int64_t)(mcu_pos - .5);
}

bool
Printer::load_stepper(ConfigSection sec, char kin_axis, std::string *err,
                      bool rail)
{
    auto s = std::make_unique<PrinterStepper>();
    s->name = sec.get_name();
    if (!lookup_pin(sec.get("step_pin"), true, false, nullptr, &s->step_pin,
                    err)
        || !lookup_pin(sec.get("dir_pin"), true, false, nullptr, &s->dir_pin,
                       err))
        return false;
    if (s->step_pin.chip != "mcu" || s->dir_pin.chip != "mcu") {
        *err = "Stepper pins must be on the main mcu (" + s->name + ")";
        return false;
    }
    // stepper.py parse_step_distance()
    s->rotation_distance = sec.getfloat("rotation_distance", 0., NAN, NAN, 0.);
    if (!sec.has("rotation_distance"))
        sec.get("rotation_distance"); // records "must be specified"
    int64_t microsteps = sec.getint("microsteps", 0, 1);
    if (!sec.has("microsteps"))
        sec.get("microsteps"); // records "must be specified"
    int64_t full_steps = sec.getint("full_steps_per_rotation", 200, 1);
    if (full_steps % 4) {
        *err = "full_steps_per_rotation invalid in section '" + s->name + "'";
        return false;
    }
    double gearing;
    if (!parse_gear_ratio(sec, &gearing, err))
        return false;
    double steps_per_rotation = (double)(full_steps * microsteps) * gearing;
    s->steps_per_rotation = steps_per_rotation;
    s->step_dist = s->rotation_distance / steps_per_rotation;
    if (sec.has("step_pulse_duration"))
        s->step_pulse_duration = sec.getfloat("step_pulse_duration", 0., 0.,
                                              .001);
    // stepper_enable.py
    std::string en = sec.get("enable_pin", "");
    if (!en.empty()) {
        if (!lookup_pin(en, true, false, "stepper_enable", &s->enable_pin,
                        err))
            return false;
        s->has_enable = true;
        // setup_enable_pin(): a shared enable line
        for (auto &o : steppers_)
            if (o->has_enable && o->enable_line == o.get()
                && o->enable_pin.chip == s->enable_pin.chip
                && o->enable_pin.pin == s->enable_pin.pin)
                s->enable_line = o.get();
    }
    if (rail) {
        // stepper.py PrinterRail (homing parameters are used by M4)
        s->endstop_pin = sec.get("endstop_pin", "");
        s->position_endstop = sec.getfloat("position_endstop", 0.);
        s->position_min = sec.getfloat("position_min", 0.);
        s->position_max = sec.getfloat("position_max", 0., NAN, NAN,
                                       s->position_min);
        if (!sec.has("position_max"))
            sec.get("position_max");
        if (s->position_endstop < s->position_min
            || s->position_endstop > s->position_max) {
            *err = "position_endstop in section '" + s->name
                   + "' must be between position_min and position_max";
            return false;
        }
        // stepper.py PrinterRail homing parameters
        s->homing_speed = sec.getfloat("homing_speed", 5., NAN, NAN, 0.);
        s->second_homing_speed = sec.getfloat(
            "second_homing_speed", s->homing_speed / 2., NAN, NAN, 0.);
        s->homing_retract_speed = sec.getfloat("homing_retract_speed",
                                               s->homing_speed, NAN, NAN, 0.);
        s->homing_retract_dist = sec.getfloat("homing_retract_dist", 5., 0.);
        if (sec.has("homing_positive_dir")) {
            s->homing_positive_dir = sec.getboolean("homing_positive_dir",
                                                    false);
        } else {
            double axis_len = s->position_max - s->position_min;
            if (s->position_endstop <= s->position_min + axis_len / 4.)
                s->homing_positive_dir = false;
            else if (s->position_endstop >= s->position_max - axis_len / 4.)
                s->homing_positive_dir = true;
            else {
                *err = "Unable to infer homing_positive_dir in section '"
                       + s->name + "'";
                return false;
            }
        }
    }
    PrinterStepper *sp = s.get();
    // Motion objects (MCU_stepper.__init__ / setup_itersolve)
    sp->se = mq_->allocate_syncemitter(sp->name.c_str(), true);
    sp->sc = syncemitter_get_stepcompress(sp->se);
    sp->invert_dir = sp->orig_invert_dir = sp->dir_pin.invert;
    stepcompress_set_invert_sdir(sp->sc, sp->dir_pin.invert);
    // setup_itersolve() of corexy.py, corexz.py, hybrid_corexy.py and
    // cartesian.py (the extruder sets its own: kin_axis 0)
    if (!rail)
        ; // extruder: extruder_stepper_alloc() by the caller
    else if (kinematics_ == "corexy" && kin_axis != 'z')
        sp->kin_sk = corexy_stepper_alloc(kin_axis == 'x' ? '+' : '-');
    else if (kinematics_ == "corexz" && kin_axis != 'y')
        sp->kin_sk = corexz_stepper_alloc(kin_axis == 'x' ? '+' : '-');
    else if (kinematics_ == "hybrid_corexy" && kin_axis == 'x')
        sp->kin_sk = corexy_stepper_alloc('-');
    else
        sp->kin_sk = cartesian_stepper_alloc(kin_axis);
    sp->oid = mcu_.create_oid();
    mcu_.register_config_callback([this, sp] { build_stepper_config(*sp); });
    if (sp->has_enable && sp->enable_line == sp)
        reserved_move_slots_++; // mcu.request_move_queue_slot()
    steppers_.push_back(std::move(s));
    return true;
}

void
Printer::register_enable_pin_config(PrinterStepper &s)
{
    // stepper_enable.py setup_enable_pin(): the MCU_digital_out of the
    // enable pin (once for steppers that share it).  Klipper sets the
    // steppers up with the toolhead, after the other sections: their
    // _build_config() (and oids) come after those of the other sections'
    // pins, so this is registered then (see load_config())
    if (!s.has_enable || s.enable_line != &s)
        return;
    PrinterStepper *sp = &s;
    mcu_.register_config_callback([this, sp] {
        sp->enable_oid = mcu_.create_oid();
        int inv = sp->enable_pin.invert;
        mcu_.add_config_cmd(fmt("config_digital_out oid=%d pin=%s value=%d"
                                " default_value=%d max_duration=0",
                                sp->enable_oid, sp->enable_pin.pin.c_str(),
                                inv, inv));
    });
}

void
Printer::build_stepper_config(PrinterStepper &s)
{
    // stepper.py MCU_stepper._build_config()
    if (s.step_pulse_duration < 0.)
        s.step_pulse_duration = .000002;
    int invert_step = s.step_pin.invert;
    const MessageParser &mp = mcu_.parser();
    int64_t ssbe = mp.get_constant_int("STEPPER_STEP_BOTH_EDGE", 0);
    int64_t sbe = mp.get_constant_int("STEPPER_BOTH_EDGE", 0);
    int64_t sou = mp.get_constant_int("STEPPER_OPTIMIZED_UNSTEP", 0);
    bool want_both_edges = s.req_step_both_edge;
    if (s.step_pulse_duration > MIN_BOTH_EDGE_DURATION)
        want_both_edges = false;
    else if (sbe && s.step_pulse_duration > MIN_OPTIMIZED_BOTH_EDGE_DURATION)
        want_both_edges = false;
    else if (!sbe && !ssbe)
        want_both_edges = false;
    else if (sou)
        want_both_edges = false;
    if (want_both_edges) {
        s.step_both_edge = true;
        invert_step = -1;
        if (sbe)
            s.step_pulse_duration = 0.;
    }
    int64_t step_pulse_ticks = mcu_.seconds_to_clock(s.step_pulse_duration);
    mcu_.add_config_cmd(fmt("config_stepper oid=%d step_pin=%s dir_pin=%s"
                            " invert_step=%d step_pulse_ticks=%u", s.oid,
                            s.step_pin.pin.c_str(), s.dir_pin.pin.c_str(),
                            invert_step, (unsigned)step_pulse_ticks));
    mcu_.add_config_cmd(fmt("reset_step_clock oid=%d clock=0", s.oid), false,
                        true);
    s.reset_cmd_tag = mcu_.command_tag("reset_step_clock oid=%c clock=%u");
    stepcompress_fill(s.sc, s.oid,
                      (uint32_t)mcu_.seconds_to_clock(MAX_STEPCOMPRESS_ERROR),
                      mcu_.command_tag("queue_step oid=%c interval=%u count=%hu"
                                       " add=%hi"),
                      mcu_.command_tag("set_next_step_dir oid=%c dir=%c"));
}

/****************************************************************
 * Stepper enable (stepper_enable.py)
 ****************************************************************/

void
Printer::send_enable(PrinterStepper &s, double print_time, bool on)
{
    s.enabled = on;
    if (!s.has_enable)
        return;
    // StepperEnablePin.set_enable() / set_disable(): a shared line changes
    // with its first user and its last
    PrinterStepper &line = *s.enable_line;
    if (on ? line.enable_count++ != 0 : --line.enable_count != 0)
        return;
    // MCU_digital_out.set_digital()
    uint64_t clock = (uint64_t)mcu_.print_time_to_clock(print_time);
    const MsgFormat *f = mcu_.lookup_command(
        "queue_digital_out oid=%c clock=%u on_ticks=%u");
    std::vector<uint8_t> cmd;
    std::string err;
    if (!f || !mcu_.parser().encode(*f, {line.enable_oid,
                                         (uint32_t)(clock & 0xffffffff),
                                         (int)(on ^ s.enable_pin.invert)},
                                    &cmd, &err))
        return;
    if (getenv("KL_TRACE_SD"))
        fprintf(stderr, "enable %s %d at pt %.3f (est %.3f)\n", s.name.c_str(),
                (int)on, print_time, mcu_.estimated_print_time(monotonic()));
    mcu_.serial().raw_send(cmd, line.enable_last_clock, clock, nullptr);
    line.enable_last_clock = clock;
}

void
Printer::check_active(double max_step_gen_time)
{
    // stepper.py MCU_stepper._check_active() -> stepper_enable.py
    // EnableTracking.motor_enable(): a motor is enabled at the time of its
    // first step (an axis that never moves is never enabled)
    for (auto &s : steppers_) {
        if (s->enabled)
            continue;
        double pt = itersolve_check_active(s->active_sk(), max_step_gen_time);
        if (pt == 0.)
            continue;
        motor_enable(*s, pt);
    }
}

void
Printer::motor_enable(PrinterStepper &s, double print_time)
{
    // stepper_enable.py EnableTracking.motor_enable() and the TMC driver's
    // enable callback (tmc.py _handle_stepper_enable)
    send_enable(s, print_time, true);
    if (!tmcs_.empty())
        tmc_enable_pending_ = true;
    if (mcu_.is_fileoutput() && !s.phase_known
        && std::any_of(tmcs_.begin(), tmcs_.end(),
                       [&s](const std::unique_ptr<Tmc2209> &t) {
                           return t->stepper_name() == s.name;
                       })) {
        // tmc.py _do_enable() (a reactor callback): the first time,
        // "Pausing toolhead to calculate phase offset" -> wait_moves()
        s.phase_known = true;
        batch_callbacks_.push_back([this] { wait_moves(); });
    }
}

void
Printer::motor_disable(PrinterStepper &s, double print_time)
{
    // EnableTracking.motor_disable() and tmc.py _do_disable()
    send_enable(s, print_time, false);
    for (auto &t : tmcs_)
        if (t->stepper_name() == s.name)
            t->do_disable();
    tmc_initialized_ = false; // set the drivers up again before a move
}

bool
Printer::set_motors_enable(const std::vector<PrinterStepper *> &list,
                           bool enable)
{
    // stepper_enable.py set_motors_enable()
    // Flush steps to ensure all auto enable callbacks invoked
    toolhead_->flush_step_generation();
    double print_time = NAN;
    bool did_change = false;
    for (PrinterStepper *s : list) {
        if (s->enabled == enable)
            continue;
        if (std::isnan(print_time)) {
            // Dwell for sufficient delay from any previous auto enable
            if (!enable)
                toolhead_->dwell(DISABLE_STALL_TIME);
            print_time = toolhead_->get_last_move_time();
        }
        if (enable)
            motor_enable(*s, print_time);
        else
            motor_disable(*s, print_time);
        did_change = true;
    }
    // Dwell to ensure sufficient delay prior to a future auto enable
    if (did_change && !enable)
        toolhead_->dwell(DISABLE_STALL_TIME);
    return did_change;
}

void
Printer::motor_off(std::string *err)
{
    (void)err;
    // stepper_enable.py motor_off()
    std::vector<PrinterStepper *> all;
    for (auto &s : steppers_)
        all.push_back(s.get());
    set_motors_enable(all, false);
    for (auto &t : tmcs_)
        t->do_disable();
    tmc_initialized_ = false;
    // kinematics clear_homing_state("xyz")
    for (auto &l : limits_) {
        l[0] = 1.;
        l[1] = -1.;
    }
}

} // namespace kl
