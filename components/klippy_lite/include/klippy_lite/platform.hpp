// Platform hooks implemented separately by the ESP-IDF and host builds.
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#pragma once

#include <cstdint>
#include <string>

namespace kl {

// Monotonic time in microseconds.
uint64_t now_us();

// Free heap bytes and lowest free heap seen so far (-1 if unknown).
int64_t heap_free_bytes();
int64_t heap_min_free_bytes();

// Track the lowest free heap between start and stop, including transient
// lows between samples.  stop returns it (-1 if unsupported).
void heap_monitor_start();
int64_t heap_monitor_stop();

// Task list with stack high-water marks (empty if unsupported)
std::string task_report();

// Motion trace: the last kTraceSize events (time, tag, three values) in
// RAM, printed after an MCU shutdown to see what the host did just before
// ("Timer too close").  Not thread safe: the klippy task only.
constexpr int kTraceSize = 96;
struct TraceEvent {
    uint64_t us;
    const char *tag;
    double a, b, c;
};
inline TraceEvent *trace_ring() {
    static TraceEvent ring[kTraceSize];
    return ring;
}
inline unsigned &trace_pos() {
    static unsigned pos = 0;
    return pos;
}
inline void trace(const char *tag, double a = 0., double b = 0., double c = 0.) {
    TraceEvent &e = trace_ring()[trace_pos()++ % kTraceSize];
    e = {now_us(), tag, a, b, c};
}
std::string trace_dump();

} // namespace kl
