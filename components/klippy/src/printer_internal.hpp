// Definitions of Printer's private module structs shared between the
// printer source files.
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#pragma once

#include "klippy/printer.hpp"

#include <cstdarg>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>

namespace kl {

// printf into a std::string (MCU commands, messages)
inline std::string
fmt(const char *f, ...) __attribute__((format(printf, 1, 2)));
inline std::string
fmt(const char *f, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, f);
    vsnprintf(buf, sizeof(buf), f, ap);
    va_end(ap);
    return buf;
}

struct Printer::OutputPin {
    std::string name;
    PinParams pin;
    int oid = -1;
    syncemitter *se = nullptr;
    double cycle_time = 0.100, max_duration = 0., scale = 1.;
    double start_value = 0., shutdown_value = 0.; // raw (after invert)
    double last_value = 0.;                       // user value
    double last_print_time = 0.;
    uint64_t last_clock = 0;
    int64_t last_pwm = 0, default_value = 0;
    int64_t duration_ticks = 0; // [pwm_tool] maximum_mcu_duration
    double mcu_last_value = 0.; // MCU_pwm._last_value (after invert)
    double pwm_max = 0.;
    int32_t set_cmd_tag = -1;
    const char *set_cmd = nullptr; // its format
    bool direct_send = false;      // see output_pin_send()
    bool pwm_tool = false; // [pwm_tool] (else [output_pin])
    bool is_pwm = true;    // [output_pin] pwm: True (pwm_tool always)
    bool hardware_pwm = false;
    // output_pin.py GCodeRequestQueue (not [pwm_tool])
    std::vector<std::pair<double, double>> rqueue; // (print time, value)
    double next_min_flush_time = 0.;
    // The request callback (print time, value) -> action, as the
    // callbacks of GCodeRequestQueue return ("discard", t) etc.; t in
    // *next_min_time.  Not set: PrinterOutputPin._set_pin()
    enum Action { NORMAL, DISCARD, RESCHEDULE, REPEAT };
    std::function<Action(double print_time, double value,
                         double *next_min_time)> apply;
    // PrinterOutputPin._set_pin() (the caller sends it when NORMAL)
    Action set_pin(double value) {
        if (value == last_value)
            return DISCARD;
        last_value = value;
        return NORMAL;
    }
};

// servo.py PrinterServo ([servo <name>]); pin->last_value is its value
struct Printer::Servo {
    std::string name;
    std::unique_ptr<Printer::OutputPin> pin;
    double min_width = .001, max_width = .002, max_angle = 180.;
    double angle_to_width = 0., width_to_value = 0.;
    double pwm_from_angle(double angle) const;
    double pwm_from_pulse_width(double width) const;
};

// kinematics/extruder.py PrinterExtruder + ExtruderStepper ([extruder])
struct Printer::Extruder : public ExtraAxis {
    double last_position = 0.;
    double nozzle_diameter = 0., filament_area = 0., max_extrude_ratio = 0.;
    double max_e_velocity = 0., max_e_accel = 0., max_e_dist = 0.;
    double instant_corner_v = 1.;
    trapq *tq = nullptr;
    // ExtruderStepper (nullptr: no step_pin/dir_pin/rotation_distance)
    PrinterStepper *stepper = nullptr;
    double config_pa = 0., config_smooth_time = 0.040;
    double pressure_advance = 0., pressure_advance_smooth_time = 0.;
    std::string motion_queue;

    bool check_move(Move &move, int ea_index, std::string *err) override;
    double calc_junction(const Move &prev_move, const Move &move,
                         int ea_index) override;
    void process_move(double print_time, const Move &move,
                      int ea_index) override;
};

// fan.py Fan ([fan] = PrinterFan)
struct Printer::Fan {
    std::string name;            // status object name ("fan")
    Printer::OutputPin *pwm = nullptr;
    Printer::OutputPin *enable = nullptr;
    double max_power = 1., kick_start_time = 0.1, off_below = 0.;
    double last_fan_value = 0., last_req_value = 0.;
};

struct Printer::Macro {
    std::string name;   // as written in the section name
    std::string alias;  // command name (upper case)
    JTemplate tmpl;
    JDict variables;
    std::string rename_existing;
    bool in_script = false;
};

struct Printer::HomingOverride {
    double start_pos[3];
    bool has_start[3] = {false, false, false};
    std::string axes = "XYZ";
    JTemplate tmpl;
    GCodeDispatch::Handler prev_G28;
    bool in_script = false;
};

struct Printer::IdleTimeout {
    double timeout = 600.;
    JTemplate tmpl;
    std::string state = "Idle";
    double last_print_start_systime = 0.;
    TimerList::Handle timer;
};

struct Printer::DelayedGcode {
    std::string name;
    JTemplate tmpl;
    double duration = 0.;
    bool inside_timer = false, repeat = false;
    TimerList::Handle timer;
};

struct Printer::DisplayStatus {
    double expire_progress = 0.;
    double progress = -1.;      // < 0: None
    bool has_message = false;   // false: None
    std::string message;
};

struct Printer::Sdcard {
    std::shared_ptr<FileSystem> fs;
    std::unique_ptr<GcodeFile> file;
    std::string file_path;
    size_t file_position = 0, file_size = 0, next_file_position = 0;
    bool work_active = false, work_started = false;
    bool must_pause_work = false, cmd_from_sd = false;
    // File data not yet run: rbuf[rpos:] (read in small chunks; lines are
    // taken out one at a time to keep the memory use low on the ESP32)
    std::string rbuf;
    size_t rpos = 0;
    std::string line; // the line being run (buffer reused between lines)
    void clear_input() {
        rbuf.clear();
        rbuf.shrink_to_fit();
        rpos = 0;
    }
};

struct Printer::PrintStats {
    PrintStatsInfo info;
    double print_start_time = -1., last_pause_time = -1.;
    double prev_pause_duration = 0., init_duration = 0.;
};

} // namespace kl
