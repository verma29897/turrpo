/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "timer.h"

/* Largest reload a 16-bit PIT divisor can express. The register value 0 means
 * 65536, which yields the slowest rate (~18.2 Hz). */
#define PIT_MAX_DIVISOR 65536u

/* Updated from the IRQ handler, read from normal context, hence volatile. */
static volatile uint64_t g_ticks;
static uint32_t g_hz;

/* Optional per-tick callback (e.g. the scheduler's preemption hook). */
static void (*g_tick_cb)(void);

void timer_set_tick_callback(void (*cb)(void))
{
    g_tick_cb = cb;
}

void timer_run_tick_callback(void)
{
    void (*cb)(void) = g_tick_cb;
    if (cb)
        cb();
}

uint16_t timer_pit_divisor(uint32_t hz, uint32_t *actual_hz_out)
{
    /* Guard the division, then let the divisor clamp bound the rate: requests
     * faster than the base frequency or slower than PIT_BASE/65536 (~18.2 Hz)
     * saturate the divisor rather than the input. */
    if (hz == 0u) hz = 1u;
    if (hz > PIT_BASE_FREQUENCY) hz = PIT_BASE_FREQUENCY;

    /* Nearest divisor: round(PIT_BASE / hz). */
    uint32_t divisor = (PIT_BASE_FREQUENCY + hz / 2u) / hz;
    if (divisor < 1u) divisor = 1u;
    if (divisor > PIT_MAX_DIVISOR) divisor = PIT_MAX_DIVISOR;

    /* Nearest-integer frequency this divisor yields (the true rate is
     * fractional). Rounding, not truncating, keeps uptime accurate: for a 100 Hz
     * request divisor 11932 gives 99.9985 Hz, which rounds to 100, not 99. */
    if (actual_hz_out)
        *actual_hz_out = (PIT_BASE_FREQUENCY + divisor / 2u) / divisor;

    /* The reload register is 16-bit; 65536 is encoded as 0. */
    return (uint16_t)(divisor & 0xFFFFu);
}

void timer_reset(uint32_t hz)
{
    g_ticks = 0;
    g_hz = hz;
}

void timer_record_tick(void)
{
    g_ticks++;
}

uint64_t timer_ticks(void)
{
    return g_ticks;
}

uint32_t timer_hz(void)
{
    return g_hz;
}

uint64_t timer_uptime_ns(void)
{
    if (g_hz == 0u) return 0;
    /* Convert whole first to avoid per-tick truncation error. */
    return (g_ticks * 1000000000ULL) / (uint64_t)g_hz;
}
