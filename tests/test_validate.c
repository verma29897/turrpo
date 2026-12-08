/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "validate.h"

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

static void test_rng_determinism(void)
{
    printf("[test] PRNG is deterministic per seed and bounded\n");
    struct rng a, b;
    rng_seed(&a, 12345);
    rng_seed(&b, 12345);
    int same = 1;
    for (int i = 0; i < 64; ++i)
        if (rng_next(&a) != rng_next(&b)) same = 0;
    CHECK(same, "same seed -> identical sequence");

    struct rng c;
    rng_seed(&c, 99999);
    rng_seed(&a, 12345);
    int differ = 0;
    for (int i = 0; i < 64; ++i)
        if (rng_next(&a) != rng_next(&c)) differ = 1;
    CHECK(differ, "different seeds -> different sequences");

    /* A zero seed is remapped away from the forbidden all-zero state. */
    struct rng z;
    rng_seed(&z, 0);
    CHECK(rng_next(&z) != 0, "zero seed still produces output");

    rng_seed(&a, 7);
    int in_range = 1;
    for (int i = 0; i < 1000; ++i) {
        uint32_t v = rng_below(&a, 10);
        if (v >= 10) in_range = 0;
    }
    CHECK(in_range, "rng_below stays in [0,n)");
    CHECK(rng_below(&a, 0) == 0, "rng_below(_,0) == 0");
}

static void test_fault_injection(void)
{
    printf("[test] fault-injection windows\n");
    struct fault_point fp;

    /* Succeed twice, then fail once, then succeed again. */
    fault_arm(&fp, 2, 1);
    CHECK(fault_should_fail(&fp) == 0, "call 1 succeeds");
    CHECK(fault_should_fail(&fp) == 0, "call 2 succeeds");
    CHECK(fault_should_fail(&fp) == 1, "call 3 fails (injected)");
    CHECK(fault_should_fail(&fp) == 0, "call 4 succeeds (window done)");
    CHECK(fp.injected == 1, "exactly one failure injected");
    CHECK(fp.calls == 4, "all calls counted");

    /* Fail a run of 3 after an initial success. */
    fault_arm(&fp, 1, 3);
    int fails = 0;
    for (int i = 0; i < 6; ++i)
        fails += fault_should_fail(&fp);
    CHECK(fails == 3, "exactly three failures in the window");

    /* fail_times == 0 means fail on every call while armed. */
    fault_arm(&fp, 0, 0);
    CHECK(fault_should_fail(&fp) == 1 && fault_should_fail(&fp) == 1, "0 means always-fail");
    fault_disarm(&fp);
    CHECK(fault_should_fail(&fp) == 0, "disarmed never fails");
}

/* --- fuzz driver: a correct invariant (monotone counter never exceeds a cap we
 *     never cross) --- */
struct good_ctx { int x; };
static void good_step(void *v, struct rng *r) { (void)r; ((struct good_ctx *)v)->x += 1; }
static int  good_check(void *v) { return ((struct good_ctx *)v)->x > 1000000 ? 1 : 0; }

/* --- fuzz driver negative control: a counter that is supposed to stay <= 10 but
 *     the step keeps incrementing it, so the invariant must break at a known
 *     iteration. --- */
struct bad_ctx { int x; };
static void bad_step(void *v, struct rng *r) { (void)r; ((struct bad_ctx *)v)->x += 1; }
static int  bad_check(void *v) { return ((struct bad_ctx *)v)->x > 10 ? 1 : 0; }

static void test_fuzz_driver(void)
{
    printf("[test] fuzz driver: holds on a true invariant, catches a planted bug\n");

    struct good_ctx g = { 0 };
    long r = fuzz_run(1, 500, good_step, good_check, &g);
    CHECK(r == -1, "true invariant holds across the run");
    CHECK(g.x == 500, "all steps executed");

    /* After step i (0-based), x == i+1; check fails when x > 10, i.e. x == 11 at
     * iteration index 10. The driver must report exactly that iteration. */
    struct bad_ctx b = { 0 };
    long viol = fuzz_run(1, 500, bad_step, bad_check, &b);
    CHECK(viol == 10, "planted violation caught at the exact iteration");
    CHECK(b.x == 11, "driver stops at the first violation");

    /* Determinism: the same seed reproduces the same outcome. */
    struct bad_ctx b2 = { 0 };
    long viol2 = fuzz_run(1, 500, bad_step, bad_check, &b2);
    CHECK(viol2 == viol, "same seed -> same result");

    /* Guard: null callbacks are rejected. */
    CHECK(fuzz_run(1, 10, 0, good_check, &g) == -1, "null step tolerated as no-op");
}

/* A fuzz context that actually consumes randomness, to confirm two runs with the
 * same seed visit the same states and a different seed diverges. */
struct rsum_ctx { uint64_t sum; };
static void rsum_step(void *v, struct rng *r) { ((struct rsum_ctx *)v)->sum += rng_below(r, 100); }
static int  rsum_check(void *v) { (void)v; return 0; }

static void test_fuzz_reproducible(void)
{
    printf("[test] seeded fuzz runs are reproducible\n");
    struct rsum_ctx a = { 0 }, b = { 0 }, c = { 0 };
    fuzz_run(0xABCD, 2000, rsum_step, rsum_check, &a);
    fuzz_run(0xABCD, 2000, rsum_step, rsum_check, &b);
    fuzz_run(0x1234, 2000, rsum_step, rsum_check, &c);
    CHECK(a.sum == b.sum, "same seed -> identical accumulated state");
    CHECK(a.sum != c.sum, "different seed -> different state");
}

static void test_metrics(void)
{
    printf("[test] metric counters\n");
    struct metric_set ms;
    metrics_init(&ms);
    int req = metric_register(&ms, "requests");
    int err = metric_register(&ms, "errors");
    CHECK(req == 0 && err == 1, "sequential registration");
    metric_add(&ms, req, 5);
    metric_add(&ms, req, 3);
    metric_add(&ms, err, 1);
    CHECK(metric_get(&ms, req) == 8, "accumulated requests");
    CHECK(metric_get(&ms, err) == 1, "accumulated errors");
    CHECK(metric_get(&ms, 99) == 0, "unknown metric reads 0");
    metric_add(&ms, 99, 1); /* ignored, no crash */

    /* Registration stops at the table limit. */
    unsigned made = 2;
    for (int i = 0; i < METRIC_MAX + 3; ++i)
        if (metric_register(&ms, "x") >= 0) made++;
    CHECK(made == METRIC_MAX, "registration stops at METRIC_MAX");
}

int main(void)
{
    test_rng_determinism();
    test_fault_injection();
    test_fuzz_driver();
    test_fuzz_reproducible();
    test_metrics();

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    if (g_failures) { printf("RESULT: FAIL\n"); return 1; }
    printf("RESULT: PASS\n");
    return 0;
}
