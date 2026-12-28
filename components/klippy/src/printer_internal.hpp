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
#include <mutex>
#include <string>
#include <vector>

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
    Printer::Heater *heater = nullptr; // the hotend heater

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
    // heater_fan.py PrinterHeaterFan
    bool heater_fan = false;
    std::vector<std::string> heater_names;
    std::vector<Printer::Heater *> heaters;
    double heater_temp = 50., fan_speed = 1., last_speed = 0.;
    TimerList::Handle timer;
};

// firmware_retraction.py
struct Printer::FirmwareRetraction {
    double retract_length = 0., retract_speed = 20.;
    double unretract_extra_length = 0., unretract_speed = 10.;
    double unretract_length = 0.;
    bool is_retracted = false;
};

// exclude_object.py
struct Printer::ExcludeObject {
    JValue objects = JValue::make_list(); // sorted by name; never changed
    std::vector<std::string> excluded;    // sorted
    std::string current;
    bool has_current = false;             // current_object is not None
    // The move transform (set up by the first excluded object)
    bool transform = false, in_excluded_region = false;
    int initial_extrusion_moves = 5;
    double offset[4] = {0., 0., 0., 0.}; // extrusion_offsets
    double last[4] = {0., 0., 0., 0.}, last_extruded[4] = {0., 0., 0., 0.};
    double last_excluded[4] = {0., 0., 0., 0.};
    double max_e_extruded = 0., max_e_excluded = 0., extruder_adj = 0.;
    bool is_excluded(const std::string &name) const;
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

// adc_temperature.py / thermistor.py: ADC value (0..1) <-> temperature
struct TempConverter {
    virtual ~TempConverter() = default;
    virtual double calc_temp(double adc) const = 0;
    virtual double calc_adc(double temp) const = 0;
};

// mcu.py MCU_adc + adc_temperature.py PrinterADCtoTemperature: an ADC pin
// sampled by the MCU (query_analog_in), its reports turned into
// temperatures.  The reports arrive on the serial thread: the callback
// runs there (as Klipper's run on its background thread).
struct Printer::AdcSensor {
    std::string name;     // config section ("extruder", "heater_bed" ...)
    PinParams pin;
    int oid = -1;
    std::unique_ptr<TempConverter> conv;
    double report_time = 0., sample_time = 0.;
    int sample_count = 0, range_check_count = 0;
    double min_sample = 0., max_sample = 0.;
    double inv_max_adc = 0.;
    int64_t report_clock = 0;
    std::function<void(double read_time, double temp)> callback;
    std::mutex lock;      // last_state
    double last_read_time = 0., last_value = 0.;
    void handle_samples(Printer &p, uint64_t next_clock,
                        const std::vector<uint16_t> &values);
    void setup_minmax(double min_temp, double max_temp);
    // get_report_time_delta() (adc_temperature.py REPORT_TIME)
    static constexpr double kReportTime = 0.300;
};

// heaters.py Heater (+ ControlBangBang / ControlPID, verify_heater.py
// HeaterCheck).  Fields under lock are used by the serial thread too.
// pid_calibrate.py ControlAutoTune: bang-bang around the target, the
// oscillation's peaks give the PID parameters (Astrom-Hagglund, then
// Ziegler-Nichols)
struct PidAutoTune {
    double heater_max_power = 1., calibrate_temp = 0.;
    bool heating = false;
    double peak = 0., peak_time = 0.;
    std::vector<std::pair<double, double>> peaks; // (time, temperature)
    double last_pwm = 0.;
    bool busy() const { return heating || peaks.size() < 12; }
    void check_peaks();
    void calc_pid(size_t pos, double *Kp, double *Ki, double *Kd) const;
    void calc_final_pid(double *Kp, double *Ki, double *Kd) const;
};

struct Printer::Heater {
    std::string name, short_name; // "extruder" / "heater_generic x", "x"
    std::string gcode_id;         // "T0", "B" ("" = not in M105)
    AdcSensor *sensor = nullptr;
    double min_temp = 0., max_temp = 0., pwm_delay = 0.3;
    double min_extrude_temp = 170.;
    double max_power = 1., min_pwm_change = 0.05;
    double smooth_time = 1., inv_smooth_time = 1.;
    std::mutex lock;
    bool can_extrude = false;
    double verify_mainthread_time = -999.;
    double last_temp = 0., smoothed_temp = 0., target_temp = 0.;
    double last_temp_time = 0.;
    double next_pwm_time = 0., last_pwm_value = 0.;
    // control: "watermark" (ControlBangBang) or "pid" (ControlPID)
    bool pid = false;
    double max_delta = 2.;
    bool heating = false;
    double Kp = 0., Ki = 0., Kd = 0., min_deriv_time = 1.;
    double temp_integ_max = 0.;
    double prev_temp = 25., prev_temp_time = 0., prev_temp_deriv = 0.;
    double prev_temp_integ = 0.;
    // MCU_pwm (software PWM, max_duration MAX_HEAT_TIME) on its own
    // command queue
    PinParams pin;
    int pwm_oid = -1;
    double pwm_cycle_time = 0.1;
    double pwm_max = 0.;
    uint64_t pwm_last_clock = 0;
    command_queue *cq = nullptr;
    // verify_heater.py HeaterCheck
    double hysteresis = 5., max_error = 120., heating_gain = 2.;
    double check_gain_time = 20.;
    bool approaching_target = false, starting_approach = false;
    double last_target = 0., goal_temp = 0., error = 0.;
    double goal_systime = 0.;
    TimerList::Handle check_timer;

    // Called with lock held
    PidAutoTune *autotune = nullptr; // PID_CALIBRATE running (lock)
    void temperature_update(Printer &p, double read_time, double temp);
    void set_pwm(Printer &p, double read_time, double value);
    bool check_busy() const; // control.check_busy() (lock held)
};

// temperature_sensor.py PrinterSensorGeneric ([temperature_sensor <name>])
struct Printer::TempSensor {
    std::string name;     // "temperature_sensor <name>"
    AdcSensor *sensor = nullptr;
    double min_temp = -273.15, max_temp = 99999999.9;
    std::mutex lock;
    double last_temp = 0., measured_min = 99999999., measured_max = 0.;
};

} // namespace kl
