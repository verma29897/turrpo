/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#ifndef TURRPO_TIMER_H
#define TURRPO_TIMER_H

#include <stdint.h>

/* 8254 PIT input frequency (Hz). The reload divisor divides this. */
#define PIT_BASE_FREQUENCY 1193182u

/* Compute the 16-bit reload value for the PIT channel-0 rate generator that
 * best approximates `hz`, and report the frequency actually achieved.
 *
 * Requests outside the PIT's range saturate the divisor: anything above
 * PIT_BASE_FREQUENCY uses divisor 1, anything below ~18.2 Hz (including 0) uses
 * the full 65536. The return value is written straight to the PIT: the reload
 * register is 16-bit, and the value 0 there means a full 65536. When
 * `actual_hz_out` is non-NULL it receives the nearest-integer frequency the
 * chosen divisor yields (the true rate is fractional). */
uint16_t timer_pit_divisor(uint32_t hz, uint32_t *actual_hz_out);

/* Reset tick accounting and record the frequency used for uptime conversion. */
void timer_reset(uint32_t hz);

/* Account for one elapsed tick. Called from the timer IRQ handler. */
void timer_record_tick(void);

/* Ticks counted since the last timer_reset(). */
uint64_t timer_ticks(void);

/* Frequency (Hz) currently driving the tick counter, 0 before timer_reset(). */
uint32_t timer_hz(void);

/* Monotonic uptime in nanoseconds, derived from ticks and the frequency. */
uint64_t timer_uptime_ns(void);

/* --- x86_64 hardware driver (kernel/arch/x86_64/pit.c), kernel build only --- */

/* Program the PIT to `hz`, register and unmask the IRQ0 handler, and reset
 * accounting. Does NOT enable CPU interrupts; the caller controls IF. */
void timer_init(uint32_t hz);

/* Boot self-test: enable interrupts, confirm the tick counter advances, then
 * disable interrupts again. Prints [TIMER][SELFTEST] PASS or FAIL. */
void timer_selftest(void);

/* Optional per-tick callback, invoked from the timer IRQ handler after the tick
 * is counted (used by the scheduler for preemption). NULL clears it. Storing a
 * function pointer is arch-neutral; the call happens in the arch driver. */
void timer_set_tick_callback(void (*cb)(void));
void timer_run_tick_callback(void);

#endif /* TURRPO_TIMER_H */
