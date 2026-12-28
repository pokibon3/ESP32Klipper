// Internal RAM and stack measurement (see mem_report.hpp).
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#include "mem_report.hpp"

#if CONFIG_PLOTTER_MEM_REPORT
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>

#include "driver/usb_serial_jtag.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "klippy/printer.hpp"

namespace {

constexpr uint32_t INT = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
constexpr int MAX_TASKS = 40;

struct Stage {
    const char *name;
    unsigned free, low, block, ms;
};
Stage stages[16];
int stage_count;
kl::Printer *printer;
TaskStatus_t before[MAX_TASKS], after[MAX_TASKS];
std::string out;

void
add(const char *fmt, ...)
{
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    out += buf;
}

void
task(void *)
{
    // Wait for the print, then measure the asked time of it
    int64_t t_boot = esp_timer_get_time();
    while (printer->snapshot().print.state != "printing"
           && esp_timer_get_time() - t_boot < 60 * 1000000LL)
        vTaskDelay(pdMS_TO_TICKS(100));
    mem_report::stage("printing");
    int n0 = uxTaskGetSystemState(before, MAX_TASKS, nullptr);
    int64_t t0 = esp_timer_get_time();
    unsigned lowest = ~0u, block = ~0u, count = 0;
    uint64_t sum = 0;
    std::string state;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(100));
        unsigned f = heap_caps_get_free_size(INT);
        lowest = f < lowest ? f : lowest;
        sum += f;
        if (count++ % 10 == 0) {
            unsigned b = heap_caps_get_largest_free_block(INT);
            block = b < block ? b : block;
        }
        int64_t s = (esp_timer_get_time() - t0) / 1000000;
        state = printer->snapshot().print.state;
        if (state != "printing" || s >= 300
            || (CONFIG_PLOTTER_MEM_REPORT_SECONDS
                && s >= CONFIG_PLOTTER_MEM_REPORT_SECONDS))
            break;
    }
    int64_t dt = esp_timer_get_time() - t0;
    int n1 = uxTaskGetSystemState(after, MAX_TASKS, nullptr);
    mem_report::stage("end");

    add("\n@@LINK_END@@\nMEM print state %s after %.1f s\n", state.c_str(),
        dt / 1e6);
    for (int i = 0; i < stage_count; i++)
        add("MEM stage %-10s %6u ms  free %6u  low %6u  block %6u\n",
            stages[i].name, stages[i].ms, stages[i].free, stages[i].low,
            stages[i].block);
    add("MEM printing: lowest %u  average %u  smallest block %u\n", lowest,
        (unsigned)(sum / count), block);
    for (int i = 0; i < n1; i++) {
        uint64_t rt = after[i].ulRunTimeCounter;
        for (int j = 0; j < n0; j++)
            if (before[j].xHandle == after[i].xHandle)
                rt -= before[j].ulRunTimeCounter;
        add("MEM task %-16s cpu %5.1f%%  stack left %u\n",
            after[i].pcTaskName, rt * 100. / dt,
            (unsigned)after[i].usStackHighWaterMark);
    }
    add("%s\nlink test done\n",
        state == "error" || state == "cancelled" ? "FAIL" : "PASS");
    for (;;) { // again and again: the link's own bytes are mixed in
        for (size_t i = 0; i < out.size(); i += 64)
            usb_serial_jtag_write_bytes(
                out.data() + i, std::min<size_t>(64, out.size() - i),
                pdMS_TO_TICKS(500));
        vTaskDelay(pdMS_TO_TICKS(3000));
    }
}

} // namespace

namespace mem_report {

void
stage(const char *name)
{
    if (stage_count < 16)
        stages[stage_count++] = {
            name, (unsigned)heap_caps_get_free_size(INT),
            (unsigned)heap_caps_get_minimum_free_size(INT),
            (unsigned)heap_caps_get_largest_free_block(INT),
            (unsigned)(esp_timer_get_time() / 1000)};
}

void
start(kl::Printer &p)
{
    printer = &p;
    xTaskCreatePinnedToCore(task, "memrep", 4096, nullptr, 2, nullptr, 0);
}

} // namespace mem_report
#endif
