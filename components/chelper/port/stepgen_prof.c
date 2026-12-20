// Step generation time per stepper and per core (ESP32 only).
//
// steppersync.c runs itersolve_generate_steps() and stepcompress_flush()
// for each stepper in its own thread.  On ESP-IDF these calls are wrapped
// at link time (-Wl,--wrap, see CMakeLists.txt), so the Klipper sources stay
// unmodified.  Times are wall time of each call, counted on the core the
// call started on.  Elsewhere stepgen_prof_get() reports nothing.
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "chelper_api.h"

#include <stdint.h>
#include <string.h>

#if defined(ESP_PLATFORM) || defined(STEPGEN_PROF_RENAMED)
#ifdef ESP_PLATFORM
#include "esp_cpu.h"   // esp_cpu_get_core_id
#include "esp_timer.h" // esp_timer_get_time
#else
// Host build: steppersync.c calls the __wrap_ names (CMakeLists.txt)
#include <time.h>
#define esp_cpu_get_core_id() 0
static int64_t
esp_timer_get_time(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}
#define __real_itersolve_generate_steps itersolve_generate_steps
#define __real_stepcompress_flush stepcompress_flush
#endif

#define PROF_SLOTS 16

struct prof_slot {
    void *key; // stepcompress of the stepper
    uint64_t gen_us[2], flush_us[2];
    uint32_t calls;
};
static struct prof_slot slots[PROF_SLOTS];

static struct prof_slot *
slot_for(void *key)
{
    for (int i = 0; i < PROF_SLOTS; i++) {
        void *k = __atomic_load_n(&slots[i].key, __ATOMIC_ACQUIRE);
        if (k == key)
            return &slots[i];
        if (!k) {
            void *expected = NULL;
            if (__atomic_compare_exchange_n(&slots[i].key, &expected, key, 0,
                                            __ATOMIC_ACQ_REL,
                                            __ATOMIC_ACQUIRE)
                || expected == key)
                return &slots[i];
        }
    }
    return NULL;
}

int32_t __real_itersolve_generate_steps(struct stepper_kinematics *sk,
                                        struct stepcompress *sc,
                                        double flush_time);
int32_t __real_stepcompress_flush(struct stepcompress *sc,
                                  uint64_t move_clock);
int32_t __wrap_itersolve_generate_steps(struct stepper_kinematics *sk,
                                        struct stepcompress *sc,
                                        double flush_time);
int32_t __wrap_stepcompress_flush(struct stepcompress *sc,
                                  uint64_t move_clock);

int32_t
__wrap_itersolve_generate_steps(struct stepper_kinematics *sk,
                                struct stepcompress *sc, double flush_time)
{
    int core = esp_cpu_get_core_id() & 1;
    int64_t t0 = esp_timer_get_time();
    int32_t ret = __real_itersolve_generate_steps(sk, sc, flush_time);
    struct prof_slot *s = slot_for(sc);
    if (s) {
        s->gen_us[core] += esp_timer_get_time() - t0;
        s->calls++;
    }
    return ret;
}

int32_t
__wrap_stepcompress_flush(struct stepcompress *sc, uint64_t move_clock)
{
    int core = esp_cpu_get_core_id() & 1;
    int64_t t0 = esp_timer_get_time();
    int32_t ret = __real_stepcompress_flush(sc, move_clock);
    struct prof_slot *s = slot_for(sc);
    if (s)
        s->flush_us[core] += esp_timer_get_time() - t0;
    return ret;
}

int
stepgen_prof_get(struct stepcompress *sc, double gen_s[2], double flush_s[2],
                 uint32_t *calls)
{
    for (int i = 0; i < PROF_SLOTS; i++) {
        if (__atomic_load_n(&slots[i].key, __ATOMIC_ACQUIRE) != sc)
            continue;
        for (int c = 0; c < 2; c++) {
            gen_s[c] = slots[i].gen_us[c] * .000001;
            flush_s[c] = slots[i].flush_us[c] * .000001;
        }
        *calls = slots[i].calls;
        return 1;
    }
    return 0;
}
#else
int
stepgen_prof_get(struct stepcompress *sc, double gen_s[2], double flush_s[2],
                 uint32_t *calls)
{
    (void)sc;
    (void)gen_s;
    (void)flush_s;
    (void)calls;
    return 0;
}
#endif
