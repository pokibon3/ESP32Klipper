// Timers of the klippy task (reactor.py timers)
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#include "klippy/timers.hpp"

#include <algorithm>

namespace kl {

TimerList::Handle
TimerList::register_timer(Callback cb, double waketime)
{
    auto t = std::make_shared<Timer>();
    t->callback = std::move(cb);
    t->waketime = waketime;
    // reactor.py builds a new list, so a pass in progress does not see it
    timers_.push_back(t);
    next_timer_ = std::min(next_timer_, waketime);
    return t;
}

void
TimerList::update_timer(const Handle &t, double waketime)
{
    if (!t)
        return;
    t->waketime = waketime;
    next_timer_ = std::min(next_timer_, waketime);
}

void
TimerList::unregister_timer(const Handle &t)
{
    if (!t)
        return;
    t->waketime = NEVER;
    timers_.erase(std::remove(timers_.begin(), timers_.end(), t),
                  timers_.end());
}

void
TimerList::register_callback(std::function<void(double)> cb)
{
    // reactor.register_callback(): a timer at NOW that removes itself
    auto self = std::make_shared<Handle>();
    *self = register_timer([this, cb = std::move(cb), self](double et) {
        Handle me = *self;
        self->reset(); // break the cycle
        unregister_timer(me);
        cb(et);
        return NEVER;
    }, NOW);
}

void
TimerList::run(double eventtime)
{
    if (running_ || eventtime < next_timer_)
        return;
    running_ = true;
    next_timer_ = NEVER;
    // The list as it is now: timers registered by a callback wait for the
    // next pass; one unregistered by a callback has waketime NEVER
    std::vector<Handle> pass = timers_;
    for (const Handle &t : pass) {
        if (eventtime >= t->waketime) {
            t->waketime = NEVER;
            double waketime = t->callback(eventtime);
            // The callback may have unregistered it (then it stays NEVER)
            if (std::find(timers_.begin(), timers_.end(), t) != timers_.end())
                t->waketime = waketime;
        }
        next_timer_ = std::min(next_timer_, t->waketime);
    }
    // Timers registered (or updated) during the pass
    for (const Handle &t : timers_)
        next_timer_ = std::min(next_timer_, t->waketime);
    running_ = false;
}

} // namespace kl
