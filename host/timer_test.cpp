// Unit test of kl::TimerList (reactor.py timer semantics)
#include <cstdio>
#include <string>
#include <vector>

#include "klippy/timers.hpp"

static int failures = 0;

static void
check(bool ok, const char *what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        failures++;
}

int
main()
{
    using kl::TimerList;
    {
        // Runs when due, in registration order; the return value is the
        // next waketime
        TimerList tl;
        std::string log;
        auto a = tl.register_timer([&](double et) {
            log += "a";
            return et + 1.;
        }, 1.);
        tl.register_timer([&](double) {
            log += "b";
            return TimerList::NEVER;
        }, 1.);
        tl.run(0.5);
        check(log.empty(), "nothing before the waketime");
        check(tl.next_waketime() == 1., "next waketime");
        tl.run(1.);
        check(log == "ab", "registration order");
        check(tl.next_waketime() == 2., "rescheduled by the return value");
        tl.run(1.5);
        tl.run(2.);
        check(log == "aba", "NEVER stops a timer");
        tl.update_timer(a, TimerList::NEVER);
        tl.run(3.);
        check(log == "aba", "update_timer(NEVER)");
        tl.update_timer(a, TimerList::NOW);
        check(tl.next_waketime() == 0., "update_timer(NOW)");
        tl.run(3.);
        check(log == "abaa", "update_timer(NOW) runs at the next pass");
    }
    {
        // A timer registered or a callback added during a pass runs at the
        // next pass (reactor.py copies its list)
        TimerList tl;
        std::string log;
        tl.register_timer([&](double) {
            log += "a";
            tl.register_callback([&](double) { log += "c"; });
            return TimerList::NEVER;
        }, TimerList::NOW);
        tl.run(1.);
        check(log == "a", "callback not in the same pass");
        tl.run(1.);
        check(log == "ac", "callback at the next pass");
        tl.run(2.);
        check(log == "ac" && tl.size() == 1, "callback runs once and is gone");
    }
    {
        // Unregistering a later timer during a pass: it does not run
        TimerList tl;
        std::string log;
        TimerList::Handle b;
        tl.register_timer([&](double) {
            log += "a";
            tl.unregister_timer(b);
            return TimerList::NEVER;
        }, TimerList::NOW);
        b = tl.register_timer([&](double) {
            log += "b";
            return TimerList::NEVER;
        }, TimerList::NOW);
        tl.run(1.);
        check(log == "a" && tl.size() == 1, "unregistered during a pass");
        // A timer unregistering itself stays unregistered
        TimerList::Handle c;
        c = tl.register_timer([&](double et) {
            log += "c";
            tl.unregister_timer(c);
            return et + 1.;
        }, TimerList::NOW);
        tl.run(2.);
        tl.run(5.);
        check(log == "ac" && tl.next_waketime() == TimerList::NEVER,
              "self-unregistered timer");
    }
    {
        // A callback that runs a nested pass (a wait inside a timer) does
        // not run the timers again
        TimerList tl;
        int n = 0;
        tl.register_timer([&](double et) {
            n++;
            tl.run(et);
            return et + 1.;
        }, TimerList::NOW);
        tl.run(1.);
        check(n == 1, "no nested pass");
    }
    printf(failures ? "timer_test FAIL\n" : "timer_test PASS\n");
    return failures ? 1 : 0;
}
