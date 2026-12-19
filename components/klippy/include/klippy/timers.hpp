// Timers of the klippy task: the timer part of Klipper's reactor.py
// (register_timer / update_timer / unregister_timer / _check_timers).
//
// A callback gets the event time (monotonic seconds) and returns the time
// it wants to run next, or NEVER.  Timers run in registration order; a
// timer registered while timers run waits for the next pass, as in
// reactor.py (it copies its timer list on register).  There are no
// greenlets here: a callback that waits (calls Printer::service()) does not
// run the other timers meanwhile, so a callback should do its work and
// return, and leave G-code to the G-code queue (Printer::submit_script).
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#pragma once

#include <functional>
#include <memory>
#include <vector>

namespace kl {

class TimerList {
public:
    static constexpr double NOW = 0.;
    static constexpr double NEVER = 9999999999999999.;
    using Callback = std::function<double(double eventtime)>;
    struct Timer {
        Callback callback;
        double waketime = NEVER;
    };
    using Handle = std::shared_ptr<Timer>;

    Handle register_timer(Callback cb, double waketime = NEVER);
    void update_timer(const Handle &t, double waketime);
    void unregister_timer(const Handle &t);
    // reactor.register_callback(): run cb once, at the next pass
    void register_callback(std::function<void(double)> cb);

    // reactor._check_timers(): run the timers due at eventtime
    void run(double eventtime);
    // Earliest waketime of all timers (NEVER if none)
    double next_waketime() const { return next_timer_; }
    size_t size() const { return timers_.size(); }

private:
    std::vector<Handle> timers_;
    double next_timer_ = NEVER;
    bool running_ = false;
};

} // namespace kl
