/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "timer.h"

#include <stdio.h>
#include <stdint.h>

static int g_checks;
static int g_failures;

#define CHECK(cond, msg)                                                   \
    do {                                                                   \
        g_checks++;                                                        \
        if (!(cond)) {                                                     \
            g_failures++;                                                  \
            printf("  FAIL (line %d): %s\n", __LINE__, (msg));             \
        }                                                                  \
    } while (0)

/* ---- divisor arithmetic ---- */
static void test_divisor_common_rates(void)
{
    printf("[test] PIT divisor for common rates\n");
    uint32_t actual = 0;

    /* 100 Hz: 1193182/100 = 11931.82 -> nearest divisor 11932, ~99.9985 Hz,
     * which rounds to 100. */
    uint16_t d = timer_pit_divisor(100u, &actual);
    CHECK(d == 11932u, "100 Hz divisor should be 11932");
    CHECK(actual == 100u, "100 Hz actual should round to 100");

    /* 1000 Hz: 1193182/1000 = 1193.18 -> 1193, actual 1000.15 -> 1000. */
    d = timer_pit_divisor(1000u, &actual);
    CHECK(d == 1193u, "1000 Hz divisor should be 1193");
    CHECK(actual == 1000u, "1000 Hz actual should round to 1000");

    /* 18 Hz is near the slowest expressible rate; divisor must stay in range. */
    d = timer_pit_divisor(18u, &actual);
    CHECK(d != 0u || actual > 0u, "18 Hz should produce a usable divisor");
    CHECK(actual >= 18u && actual <= 19u, "18 Hz actual within range");
}

static void test_divisor_clamping(void)
{
    printf("[test] PIT divisor clamps extreme requests\n");
    uint32_t actual = 0;

    /* hz below the slowest rate clamps up: the true divisor would exceed 65536,
     * so it saturates at 65536, encoded as reload 0, giving ~18.2 -> 18 Hz. */
    uint16_t d = timer_pit_divisor(1u, &actual);
    CHECK(d == 0u, "sub-18 Hz request saturates to reload 0 (==65536)");
    CHECK(actual == 18u, "slowest rate rounds to 18 Hz");

    d = timer_pit_divisor(0u, &actual);
    CHECK(d == 0u, "0 Hz is clamped, not divide-by-zero");
    CHECK(actual == 18u, "0 Hz clamps to slowest rate");

    /* hz above the base frequency clamps down to divisor 1 (fastest). */
    d = timer_pit_divisor(5000000u, &actual);
    CHECK(d == 1u, "above-base request clamps to divisor 1");
    CHECK(actual == PIT_BASE_FREQUENCY, "fastest rate equals the base frequency");

    d = timer_pit_divisor(PIT_BASE_FREQUENCY, &actual);
    CHECK(d == 1u, "exactly base frequency uses divisor 1");
}

static void test_divisor_null_out(void)
{
    printf("[test] divisor accepts a NULL actual-out pointer\n");
    uint16_t d = timer_pit_divisor(100u, NULL);
    CHECK(d == 11932u, "divisor is computed even without actual_hz_out");
}

/* ---- tick and uptime accounting ---- */
static void test_tick_accounting(void)
{
    printf("[test] tick counting and reset\n");
    timer_reset(100u);
    CHECK(timer_ticks() == 0u, "reset zeroes the tick counter");
    CHECK(timer_hz() == 100u, "reset records the frequency");

    for (int i = 0; i < 250; ++i) timer_record_tick();
    CHECK(timer_ticks() == 250u, "250 ticks counted");

    timer_reset(1000u);
    CHECK(timer_ticks() == 0u, "reset clears accumulated ticks");
    CHECK(timer_hz() == 1000u, "reset updates the frequency");
}

static void test_uptime_conversion(void)
{
    printf("[test] uptime nanosecond conversion\n");
    timer_reset(100u);
    CHECK(timer_uptime_ns() == 0u, "no ticks means zero uptime");

    for (int i = 0; i < 100; ++i) timer_record_tick();
    /* 100 ticks at 100 Hz == exactly one second. */
    CHECK(timer_uptime_ns() == 1000000000ULL, "100 ticks @100Hz == 1s");

    timer_reset(1000u);
    for (int i = 0; i < 1500; ++i) timer_record_tick();
    /* 1500 ticks at 1000 Hz == 1.5 seconds. */
    CHECK(timer_uptime_ns() == 1500000000ULL, "1500 ticks @1000Hz == 1.5s");
}

static void test_uptime_before_reset(void)
{
    printf("[test] uptime is safe before any reset\n");
    /* A fresh program state has g_hz == 0; uptime must not divide by zero. */
    timer_reset(0u);
    timer_record_tick();
    CHECK(timer_uptime_ns() == 0u, "zero frequency yields zero, not a trap");
}

int main(void)
{
    test_divisor_common_rates();
    test_divisor_clamping();
    test_divisor_null_out();
    test_tick_accounting();
    test_uptime_conversion();
    test_uptime_before_reset();

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    if (g_failures) { printf("RESULT: FAIL\n"); return 1; }
    printf("RESULT: PASS\n");
    return 0;
}
