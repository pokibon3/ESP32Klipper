// The printer object: builds the host side of Klipper from printer.cfg
// and runs G-code on it.  Ports (subsets of) klippy.py, pins.py,
// stepper.py, stepper_enable.py, kinematics/corexy.py, gcode_move.py,
// extras/pwm_tool.py, extras/output_pin.py, extras/input_shaper.py and
// extras/force_move.py.
//
// Threading: everything runs on one task (the "klippy" task).  Call
// service() regularly while idle; long operations (moves, M400) call it
// themselves while they wait for the MCU.
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "chelper_api.h"
#include "klippy/configfile.hpp"
#include "klippy/files.hpp"
#include "klippy/gcode.hpp"
#include "klippy/jinja.hpp"
#include "klippy/mcu_endstop.hpp"
#include "klippy/timers.hpp"
#include "klippy/tmc2209.hpp"
#include "klippy_lite/motion.hpp"
#include "mcu_link/mcu.hpp"

namespace kl {

struct TempConverter;

// pins.py: "[^|~][!][chip:]pin"
struct PinParams {
    std::string chip = "mcu";
    std::string pin;
    bool invert = false;
    int pullup = 0; // 1 = pull-up, -1 = pull-down
};
bool parse_pin(const std::string &desc, bool can_invert, bool can_pullup,
               PinParams *out, std::string *err);

// Buffering for this port (see m1_bench / README for the measurements)
struct PrinterOptions {
    double buffer_time_high = 0.4;
    MotionQueuingConfig queuing = [] {
        MotionQueuingConfig c;
        c.history_expire = 0.25; // homing reads step history at trigger time
        c.bgflush_sg_low = 0.10;
        c.bgflush_sg_high = 0.20;
        return c;
    }();
    size_t lookahead_max_moves = 32;
    // Keep printer.cfg (sections and raw options) after loading for the
    // "configfile" status object (Moonraker/Mainsail).  Off on the CYD to
    // save RAM.
    bool keep_config = false;
};

class Printer;

// stepper.py MCU_stepper + the [stepper_*] rail options
struct PrinterStepper {
    std::string name;            // "stepper_x"
    int oid = -1;
    PinParams step_pin, dir_pin;
    double rotation_distance = 0., step_dist = 0.;
    double steps_per_rotation = 0.;
    bool invert_dir = false, orig_invert_dir = false; // dir_pin inversion
    trapq *motion_trapq = nullptr; // the trapq it follows (set_trapq())
    double step_pulse_duration = -1.; // < 0: not set
    bool req_step_both_edge = false, step_both_edge = false;
    syncemitter *se = nullptr;
    stepcompress *sc = nullptr;
    stepper_kinematics *kin_sk = nullptr;   // kinematics (corexy/cartesian)
    stepper_kinematics *shaper_sk = nullptr; // input shaper wrapper
    double mcu_position_offset = 0.;
    // stepper_enable.py
    bool has_enable = false;
    PinParams enable_pin;
    int enable_oid = -1;
    // stepper_enable.py StepperEnablePin: steppers with the same enable
    // pin share the first one's line (enable_line; enable_count there)
    PrinterStepper *enable_line = this;
    int enable_count = 0;
    bool enabled = false;
    bool phase_known = false; // tmc.py mcu_phase_offset (batch mode)
    uint64_t enable_last_clock = 0;
    // rail
    double position_min = 0., position_max = 0., position_endstop = 0.;
    double homing_speed = 5., second_homing_speed = 2.5;
    double homing_retract_speed = 5., homing_retract_dist = 5.;
    bool homing_positive_dir = false;
    std::string endstop_pin;
    McuEndstop *endstop = nullptr;  // rail endstop (homing)
    Tmc2209 *virtual_tmc = nullptr; // set for tmc virtual_endstop rails
    int32_t reset_cmd_tag = -1;
    std::string short_name() const { return name.substr(8); } // "x"

    // FORCE_MOVE / STEPPER_BUZZ: force_move.py's kinematics for a while
    stepper_kinematics *force_sk = nullptr;
    stepper_kinematics *active_sk() const {
        return force_sk ? force_sk : shaper_sk ? shaper_sk : kin_sk;
    }
    int64_t get_mcu_position() const;
};

// print_stats.py status
struct PrintStatsInfo {
    std::string filename, state = "standby", message;
    double total_duration = 0., print_duration = 0.;
};

// virtual_sdcard.py status
struct SdcardInfo {
    bool is_active = false;
    std::string file_path;
    size_t file_position = 0, file_size = 0;
    double progress = 0.;
};

// Status for a local UI or an API task: a copy made by the klippy task a
// few times per second (Printer::snapshot() may be called from any task)
struct PrinterSnapshot {
    uint32_t seq = 0;          // increases on every update
    bool ready = false;        // klippy state "ready"
    std::string state_message; // startup / shutdown reason
    PrintStatsInfo print;      // print_stats
    double progress = 0.;      // virtual_sdcard
    bool sd_active = false;
    double live_pos[4] = {0., 0., 0., 0.}; // motion_report live_position
    double live_velocity = 0.;
    double live_extruder_velocity = 0.;
    double gcode_pos[3] = {0., 0., 0.}; // gcode_move gcode_position
    std::string homed_axes;
    double axis_min[3] = {0., 0., 0.}, axis_max[3] = {0., 0., 0.};
    std::string pen_pin;  // first [pwm_tool]/[output_pin] (pen solenoid)
    // [gcode_macro _BUTTON] variable_<key>_file: the file a board's key
    // prints (key name, file; "" = none), e.g. g8_file for the key on G8
    std::vector<std::pair<std::string, std::string>> button_files;
    double pen_value = 0.;
    double speed_factor = 100.; // M220 (percent)
    bool busy = false;    // a submitted command is running
    size_t queued = 0;    // submitted commands waiting
    std::string last_error; // last "!! " response
    uint32_t error_seq = 0; // increases with every "!! " response
};

// gcode_move.py state
// Host CPU accounting (diagnostics)
struct PrinterStats {
    double wait_s = 0.;       // sleeping while waiting for the MCU
    double render_s = 0.;     // rendering G-code macro templates
    uint64_t renders = 0;
    double flush_s = 0.;      // background step flushing (step generation)
    double move_s = 0.;       // toolhead.move (lookahead, trapq)
    double tick_s = 0.;       // clock sync etc.
};

struct GCodeMoveState {
    bool absolute_coord = true, absolute_extrude = true;
    double base_position[4] = {0., 0., 0., 0.};
    double last_position[4] = {0., 0., 0., 0.};
    double homing_position[4] = {0., 0., 0., 0.};
    double speed = 25.;
    double speed_factor = 1. / 60.;
    double extrude_factor = 1.;
};

class Printer {
public:
    struct Sdcard;      // virtual_sdcard state (printer_internal.hpp)
    struct PrintStats;  // print_stats state
    explicit Printer(const PrinterOptions &opt = PrinterOptions());
    ~Printer();
    Printer(const Printer &) = delete;
    Printer &operator=(const Printer &) = delete;

    // Config phase: parse printer.cfg and create all objects.  Unsupported
    // sections/options are collected in warnings().  [include] files come
    // from set_config_store(), which is called first.
    bool load_config(const std::string &text, std::string *err,
                     const std::string &filename = "printer.cfg");
    const std::vector<std::string> &warnings() const { return warnings_; }

    // Connect to the MCU (port from the caller; [mcu] serial is a Linux
    // path) and send the configuration.  Ends in the "ready" state.
    bool connect(const std::string &port, int baud, std::string *err);
    // Batch mode (klippy.py -o <out_path> -d <dict_path>): write the MCU
    // commands to a file, as Klipper does, to compare the two
    // (tools/klipper_ref).  Ends in the "ready" state.
    bool connect_file(const std::string &out_path,
                      const std::string &dict_path, std::string *err);
    // gcode.py request_restart('exit') at the end of a batch run: motors
    // off, then flush everything
    void finish_batch();
    // Batch mode: one pass of the reactor timers after each 4096-byte
    // chunk of G-code input (gcode.py _process_data, reactor.py
    // _check_timers): the flush timer, the timers (timers()), then the
    // callbacks registered before this pass
    void batch_pass();
    // [mcu] serial / baud from printer.cfg (ESP32: "uart:<n>:<tx>:<rx>")
    const std::string &mcu_serial() const { return mcu_serial_; }
    int mcu_baud() const { return mcu_baud_; }
    // FIRMWARE_RESTART, MCU side: ask the MCU to reset itself (klippy
    // task).  The host must then restart and connect again.
    bool reset_mcu();
    // FIRMWARE_RESTART / RESTART G-code, host side: called after
    // reset_mcu() (klippy task).  Without one the commands report an error.
    void set_restart_handler(std::function<void()> fn) {
        restart_handler_ = std::move(fn);
    }
    void disconnect();
    bool is_ready() const { return ready_ && !mcu_.is_shutdown(); }
    std::string state_message() const;

    // G-code
    GCodeDispatch &gcode() { return gcode_; }
    bool run_script(const std::string &script, std::string *err) {
        return gcode_.run_script(script, err);
    }

    // Host loop: clock sync, background step flushing, lookahead priming
    void service();
    // toolhead.wait_moves() (M400)
    void wait_moves();
    // reactor.py timers (klippy task only).  They run in service(), so also
    // while a command waits for the MCU, and in batch mode once per
    // batch_pass().  See klippy/timers.hpp.
    TimerList &timers() { return timers_; }

    // Main loop of the klippy task: runs submitted commands, the SD card
    // print (virtual_sdcard work timer) and background work.  Call it
    // continuously; one call takes at most ~50 ms plus one G-code line.
    void poll();
    // Queue a G-code script from another task (UI, API).  Runs in poll()
    // between file lines (gcode_mutex in klippy); done() is called there.
    // note: shown in the console ("// note") just before the script runs,
    // e.g. who started a print
    void submit_script(std::string script,
                       std::function<void(bool ok, const std::string &err)>
                           done = nullptr,
                       std::string note = "");
    // printer.cfg for [include] and SAVE_CONFIG: its directory and name.  Without one
    // SAVE_CONFIG reports that it cannot read the file.
    void set_config_store(std::shared_ptr<FileSystem> fs,
                          const std::string &name = "printer.cfg");
    // configfile.set() / remove_section(): settings for SAVE_CONFIG
    void config_set(const std::string &section, const std::string &option,
                    const std::string &value);
    void config_remove_section(const std::string &section);
    // Storage for virtual_sdcard ([virtual_sdcard] path is ignored)
    void set_filesystem(std::shared_ptr<FileSystem> fs);
    PrintStatsInfo print_stats();
    SdcardInfo sdcard_status();
    std::shared_ptr<FileSystem> filesystem();
    // Latest status copy (any task)
    PrinterSnapshot snapshot();

    // API (Moonraker) support.  get_status() / object_names() must run on
    // the klippy task: use run_on_klippy() from other tasks.
    JValue get_status(const std::string &name) { return status_object(name); }
    std::vector<std::string> object_names();
    // "ready", "startup", "shutdown" or "error" (webhooks state)
    std::string klippy_state() const;
    // Run fn on the klippy task (between G-code lines, or while it waits
    // for the MCU) and wait for it.  false = klippy did not start it within
    // timeout, and it never will (so fn may capture the caller's locals).
    bool run_on_klippy(std::function<void()> fn, double timeout = 5.);
    // Every G-code response (called on the klippy task)
    void add_response_listener(std::function<void(const std::string &)> fn) {
        response_listeners_.push_back(std::move(fn));
    }

    // Accessors (tests, status)
    Mcu &mcu() { return mcu_; }
    ToolHead &toolhead() { return *toolhead_; }
    MotionQueuing &motion_queuing() { return *mq_; }
    std::vector<std::unique_ptr<PrinterStepper>> &steppers() { return steppers_; }
    std::vector<std::unique_ptr<Tmc2209>> &tmcs() { return tmcs_; }
    PrinterStepper *lookup_stepper(const std::string &name);
    bool query_mcu_position(PrinterStepper &s, int64_t *pos, std::string *err);
    const GCodeMoveState &gcode_move() const { return gm_; }
    PrinterStats &stats() { return stats_; }
    double monotonic() const;

private:
    struct OutputPin;
    struct Macro;
    struct HomingOverride;
    struct IdleTimeout;
    struct DelayedGcode;
    struct Fan;
    struct Servo;
    struct Extruder;
    struct DisplayStatus;
    struct AdcSensor;
    struct Heater;
    struct TempSensor;
    struct FirmwareRetraction;
    struct ExcludeObject;

    // extras/input_shaper.py InputShaperParams + AxisInputShaper
    struct ShaperParams {
        char axis = 'x';
        std::string type;
        double freq = 0., damping = 0.1;
        std::vector<double> A, T; // current pulses (n = A.size())
    };

    // stepper.py PrinterStepper (+ PrinterRail when rail is true)
    bool load_stepper(ConfigSection sec, char kin_axis, std::string *err,
                      bool rail = true);
    // The kinematic steppers (stepper_x, _y, _z: the first three of
    // steppers_, which also holds the extruder stepper)
    std::vector<PrinterStepper *> kin_steppers() const {
        std::vector<PrinterStepper *> v;
        for (size_t i = 0; i < steppers_.size() && i < 3; i++)
            v.push_back(steppers_[i].get());
        return v;
    }
    bool load_output_pin(ConfigSection sec, bool pwm_tool, std::string *err);
    void output_pin_flush(OutputPin &p, double must_flush_time);
    // mcu.py MCU_pwm / MCU_digital_out: config commands, set_pwm()
    // pwm_tool.py MCU_queued_pwm ([pwm_tool])
    void queued_pwm_config(OutputPin &p);
    void queued_pwm_send_update(OutputPin &p, uint64_t clock, int64_t val);
    void queued_pwm_intermediate(OutputPin &p, uint64_t clock);
    void queued_pwm_set(OutputPin &p, double print_time, double value);
    void output_pin_config(OutputPin &p);
    void output_pin_send(OutputPin &p, double print_time, double value);
    // GCodeRequestQueue: request queue, flush callback, async request
    void output_pin_setup_queue(OutputPin &p);
    void output_pin_queue_gcode_request(OutputPin &p, double value);
    void output_pin_async_request(OutputPin &p, double value,
                                  double print_time);
    // MCU_pwm.next_aligned_print_time()
    double output_pin_aligned_time(OutputPin &p, double print_time,
                                   double allow_early);
    // kinematics/extruder.py (extruder.cpp)
    bool load_extruder(std::set<std::string> *handled, std::string *err);
    bool extruder_setup_heater(std::string *err);
    void extruder_connect();
    void set_pressure_advance(double pressure_advance, double smooth_time);
    void register_extruder_commands();
    bool cmd_SET_E_ROTATION_DISTANCE(PrinterStepper &s, GCodeCommand &g,
                                     std::string *err);
    // heaters.py, heater_bed.py, heater_generic, verify_heater.py,
    // temperature_sensor.py (heaters.cpp); thermistor.py,
    // adc_temperature.py, mcu.py MCU_adc (temperature.cpp)
    bool load_sensor_types(std::set<std::string> *handled, std::string *err);
    AdcSensor *setup_sensor(ConfigSection sec, std::string *err);
    void adc_config(AdcSensor &a);
    Heater *setup_heater(ConfigSection sec, const std::string &gcode_id,
                         std::string *err);
    bool load_heater_section(const std::string &name, std::string *err);
    bool load_temperature_sensor(const std::string &name, std::string *err);
    void register_heaters_commands();
    void heaters_connect();
    void heaters_shutdown();
    void turn_off_all_heaters();
    std::string heaters_get_temp(double eventtime);
    void heater_get_temp(Heater &h, double eventtime, double *temp,
                         double *target);
    bool heater_set_temp(Heater &h, double degrees, std::string *err);
    bool set_temperature(Heater &h, double temp, bool wait, std::string *err);
    double heater_check_event(Heater &h, double eventtime);
    void register_pid_calibrate();
    bool cmd_pid_calibrate(Heater &h, GCodeCommand &g, std::string *err);
    bool cmd_temperature_wait(Heater *h, TempSensor *t, GCodeCommand &g,
                              std::string *err);
    double heaters_stats(double eventtime);
    JValue heater_status(Heater &h);
    Heater *lookup_heater(const std::string &short_name);
    // servo.py (servo.cpp)
    bool load_servos(std::set<std::string> *handled, std::string *err,
                     const std::string &only = "");
    // fan.py (fan.cpp)
    bool load_fan(std::set<std::string> *handled, std::string *err);
    Fan *setup_fan(ConfigSection sec, double default_shutdown_speed,
                   std::string *err);
    bool load_heater_fan(const std::string &name, std::string *err);
    bool heater_fans_lookup(std::string *err);
    void heater_fans_ready();
    int fan_apply_speed(Fan &f, double print_time, double value,
                        double *next_min_time); // an OutputPin::Action
    void fan_request_restart(double print_time);
    bool load_input_shaper(ConfigSection sec, std::string *err);
    bool apply_input_shaper(std::string *err);
    bool update_input_shaping(std::string *err);
    void register_input_shaper_commands();
    void build_stepper_config(PrinterStepper &s);
    void register_enable_pin_config(PrinterStepper &s);
    void set_section_order(const std::string &section);
    void register_commands();
    void setup_toolhead_hooks();
    bool check_move(Move &m, std::string *err);
    void check_active(double max_step_gen_time);
    bool tmc_init(std::string *err);
    // Normal mode: set the drivers up before the first move (see .cpp)
    bool tmc_prepare(std::string *err);
    void motor_off(std::string *err);
    // stepper_enable.py set_motors_enable() (true if one changed)
    bool set_motors_enable(const std::vector<PrinterStepper *> &list,
                           bool enable);
    void motor_enable(PrinterStepper &s, double print_time);
    void motor_disable(PrinterStepper &s, double print_time);
    // force_move.py (force_move.cpp)
    bool load_force_move(std::set<std::string> *handled, std::string *err);
    void manual_move(PrinterStepper &s, double dist, double speed,
                     double accel);
    bool enable_force_move_ = false;
    stepper_kinematics *force_sk_ = nullptr;
    trapq *force_trapq_ = nullptr;
    void send_enable(PrinterStepper &s, double print_time, bool on);
    void throttle();
    // gcode_macro.py / homing_override.py
    bool load_macros(std::set<std::string> *handled, std::string *err);
    JDict template_context();
    JValue status_object(const std::string &name);
    JValue cpu_stats() const; // system_stats.cpu (ESP32 addition)
    bool run_template(const JTemplate &t, const std::string &name,
                      const std::vector<const JDict *> &layers,
                      std::string *err);
    std::unique_ptr<JDict> base_context_; // printer + action_* (built once)
    // reactor.pause(): sleep while keeping clock sync alive (no flushing)
    void pause(double seconds);
    bool setup_endstops(std::string *err);
    bool sync_mcu_position(PrinterStepper &s, std::string *err);
    void note_homing_end(PrinterStepper &s);
    // kinematics calc_position() from stepper commanded positions
    void calc_position(const double spos[3], double out[3]) const;
    // axes: all the axes of this G28
    bool home_axis(int axis, const std::vector<int> &axes, std::string *err);
    bool homing_move(PrinterStepper &rail, const double movepos[3],
                     double speed, bool check_triggered, bool *no_movement,
                     std::string *err);
    void invoke_shutdown(const std::string &msg);
    // idle_timeout.py (idle_timeout.cpp)
    bool load_idle_timeout(std::set<std::string> *handled, std::string *err);
    void idle_timeout_ready();
    void idle_sync_print_time(double curtime, double print_time,
                              double est_print_time);
    double idle_transition_idle_state(double eventtime);
    double idle_check_idle_timeout(double eventtime);
    double idle_timeout_handler(double eventtime);
    JValue idle_timeout_status(double eventtime);
    // gcode_arcs.py (gcode_arcs.cpp)
    bool load_gcode_arcs(std::set<std::string> *handled, std::string *err);
    bool cmd_arc(GCodeCommand &g, bool clockwise, std::string *err);
    double arc_mm_per_segment_ = 1.;
    int arc_plane_ = 0; // G17 XY, G18 XZ, G19 YZ
    // gcode_move.py: gcode_position, reset_last_position() and
    // move_with_transform() ([exclude_object], exclude_object.cpp)
    void gcode_position(double p[4]) const;
    void reset_last_position();
    bool move_with_transform(const double newpos[4], double speed,
                             std::string *err);
    // exclude_object.py (exclude_object.cpp)
    bool load_exclude_object(std::set<std::string> *handled, std::string *err);
    void exclude_object_reset_file();
    void exclude_object_add(JValue definition);
    void exclude_object_exclude(const std::string &name);
    // firmware_retraction.py (firmware_retraction.cpp)
    bool load_firmware_retraction(std::set<std::string> *handled,
                                  std::string *err);
    // delayed_gcode.py (delayed_gcode.cpp)
    bool load_delayed_gcode(std::set<std::string> *handled, std::string *err);
    void delayed_gcode_ready();
    double delayed_gcode_event(DelayedGcode &d, double eventtime);
    // display_status.py, respond.py
    bool load_display_status(std::set<std::string> *handled, std::string *err);
    JValue display_status_status(double eventtime);
    bool load_respond(std::set<std::string> *handled, std::string *err);
    void set_position(const double pos[3], const char *homing_axes);

    // G-code handlers (gcode_move.py, toolhead.py, stepper_enable.py ...)
    bool cmd_G1(GCodeCommand &g, std::string *err);
    bool cmd_G28(GCodeCommand &g, std::string *err);
    bool cmd_QUERY_ENDSTOPS(GCodeCommand &g, std::string *err);
    bool cmd_G4(GCodeCommand &g, std::string *err);
    bool cmd_G92(GCodeCommand &g, std::string *err);
    bool cmd_M114(GCodeCommand &g, std::string *err);
    bool cmd_M220(GCodeCommand &g, std::string *err);
    bool cmd_SET_GCODE_OFFSET(GCodeCommand &g, std::string *err);
    bool cmd_SET_VELOCITY_LIMIT(GCodeCommand &g, std::string *err);
    bool cmd_SET_KINEMATIC_POSITION(GCodeCommand &g, std::string *err);
    bool cmd_GET_POSITION(GCodeCommand &g, std::string *err);

    PrinterOptions opt_;
    ConfigFile config_;
    std::vector<std::string> warnings_;
    Mcu mcu_;
    std::unique_ptr<MotionQueuing> mq_;
    std::unique_ptr<ToolHead> toolhead_;
    GCodeDispatch gcode_;
    GCodeMoveState gm_;
    PrinterStats stats_;
    void sleep_s(double s); // sleep, counted in stats_.wait_s
    std::vector<std::unique_ptr<PrinterStepper>> steppers_;
    std::vector<std::unique_ptr<OutputPin>> output_pins_;
    // Pins of [fan] (not [output_pin]: no SET_PIN, no status object)
    std::vector<std::unique_ptr<OutputPin>> fan_pins_;
    std::vector<std::unique_ptr<Fan>> fans_;
    Fan *fan_ = nullptr; // [fan]
    std::vector<std::unique_ptr<Servo>> servos_;
    std::unique_ptr<Extruder> extruder_;
    // heaters.py PrinterHeaters
    std::vector<std::unique_ptr<AdcSensor>> adc_sensors_;
    std::vector<std::unique_ptr<Heater>> heaters_;
    std::vector<std::unique_ptr<TempSensor>> temp_sensors_;
    std::map<std::string, std::function<std::unique_ptr<TempConverter>(
                              ConfigSection, std::string *)>>
        sensor_factories_;
    std::vector<std::string> available_heaters_, available_sensors_;
    // gcode_id (M105) -> heater or sensor
    std::map<std::string, std::pair<Heater *, TempSensor *>> gcode_id_to_sensor_;
    bool heaters_commands_ = false;
    TimerList::Handle heaters_stats_timer_;
    std::vector<std::unique_ptr<Tmc2209>> tmcs_;
    std::vector<std::unique_ptr<McuEndstop>> endstops_;
    std::vector<std::unique_ptr<Macro>> macros_;
    std::unique_ptr<HomingOverride> homing_override_;
    std::unique_ptr<IdleTimeout> idle_;
    std::vector<std::unique_ptr<DelayedGcode>> delayed_gcodes_;
    std::unique_ptr<DisplayStatus> display_;
    std::unique_ptr<FirmwareRetraction> retraction_;
    std::unique_ptr<ExcludeObject> exclude_;
    std::unique_ptr<Sdcard> sd_;
    std::unique_ptr<PrintStats> pstats_;
    bool has_pause_resume_ = false;
    bool is_paused_ = false, sd_paused_ = false, pause_command_sent_ = false;
    double recover_velocity_ = 50.;
    std::map<std::string, GCodeMoveState> saved_states_;
    struct Pending {
        std::string script;
        std::function<void(bool, const std::string &)> done;
        std::string note;
    };
    std::mutex pending_lock_;
    std::deque<Pending> pending_;
    bool run_pending();
    std::atomic<bool> running_cmd_{false};
    // run_on_klippy() calls
    struct KlippyCall;
    std::mutex calls_lock_;
    std::deque<std::shared_ptr<KlippyCall>> calls_;
    const void *klippy_thread_ = nullptr;
    void run_calls();
    std::vector<std::function<void(const std::string &)>> response_listeners_;
    std::function<void()> restart_handler_;
    // ConfigAutoSave (save_config.cpp)
    bool cmd_save_config(std::string *err);
    std::vector<AutoSaveSection> autosave_;
    JValue save_pending_;
    bool save_config_pending_ = false;
    std::shared_ptr<FileSystem> config_fs_;
    std::string config_name_ = "printer.cfg";
    // printer.cfg as loaded (opt_.keep_config)
    std::vector<std::pair<std::string,
                          std::vector<std::pair<std::string, std::string>>>>
        config_copy_;
    bool status_more(const std::string &name, JValue *out);
    double print_time_start_ = -1.;
    std::string mcu_serial_;
    int mcu_baud_ = 250000;
    // Status copy for other tasks
    std::mutex snapshot_lock_;
    PrinterSnapshot snapshot_;
    TimerList timers_;
    TimerList::Handle snapshot_timer_;
    std::string last_error_;
    uint32_t error_seq_ = 0;
    void publish_snapshot(double now);
    // virtual_sdcard.py / print_stats.py / pause_resume.py
    bool load_sdcard(std::set<std::string> *handled, std::string *err);
    void sd_work_slice();
    void sd_do_pause();
    bool sd_do_resume(std::string *err);
    void sd_do_cancel();
    void sd_reset_file();
    bool sd_load_file(const std::string &name, std::string *err);
    std::vector<TmcUartBus *> tmc_buses_;
    std::vector<std::unique_ptr<TmcUartBus>> tmc_bus_owned_;
    bool tmc_enable_pending_ = false, tmc_initialized_ = false;
    std::vector<std::function<void()>> batch_callbacks_;
    bool in_flush_ = false; // re-entrancy guard for step flushing
    // TMC error checks run in a background thread (klippy: reactor timer)
    std::thread tmc_thread_;
    std::atomic<bool> tmc_thread_stop_{false};
    std::atomic<bool> tmc_error_{false};
    std::mutex tmc_error_lock_;
    std::string tmc_error_msg_;
    void tmc_check_thread();
    std::string shutdown_msg_;
    ShaperParams shaper_[3];    // x, y, z
    bool have_input_shaper_ = false; // [input_shaper] section
    // [printer]
    // pins.py PrinterPins.lookup_pin(): "chip:pin" -> how it is used
    struct PinUse {
        std::string share_type; // "" = may not be shared
        bool invert;
        int pullup;
    };
    std::map<std::string, PinUse> active_pins_;
    std::set<std::string> allow_multi_use_pins_; // [duplicate_pin_override]
public:
    bool lookup_pin(const std::string &desc, bool can_invert, bool can_pullup,
                    const char *share_type, PinParams *out, std::string *err);
private:
    std::string kinematics_;
    double max_z_velocity_ = 0., max_z_accel_ = 0.;
    // corexy.py limits: (min, max) per axis; min > max = not homed
    double limits_[3][2] = {{1., -1.}, {1., -1.}, {1., -1.}};
    double axes_min_[3] = {0., 0., 0.}, axes_max_[3] = {0., 0., 0.};
    int reserved_move_slots_ = 0;
    bool ready_ = false;
    double last_move_submit_ = 0.;
    double priming_start_ = -1.;
    double last_service_ = 0.;  // monotonic() of the last service() // first move waiting in "Priming" (-1: none)
};

} // namespace kl
