/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#ifndef TURRPO_VALIDATE_H
#define TURRPO_VALIDATE_H

#include <stdint.h>

/* ---- deterministic PRNG (xorshift64) ---- */
struct rng { uint64_t s; };
void     rng_seed(struct rng *r, uint64_t seed);
uint64_t rng_next(struct rng *r);
uint32_t rng_below(struct rng *r, uint32_t n); /* in [0,n); 0 when n==0 */

/* ---- fault injection ---- */
struct fault_point {
    int      armed;
    uint64_t fail_after; /* succeed this many queries first */
    uint64_t fail_times; /* then inject this many failures (0 = fail while armed) */
    uint64_t calls;      /* total should_fail queries */
    uint64_t injected;   /* failures actually injected */
};
void fault_arm(struct fault_point *fp, uint64_t fail_after, uint64_t fail_times);
void fault_disarm(struct fault_point *fp);
int  fault_should_fail(struct fault_point *fp); /* 1 = inject a failure on this call */

/* ---- property-based fuzz driver ----
 * Runs `iters` random steps; after each step it evaluates the invariant. Returns
 * -1 if the invariant held throughout, otherwise the 0-based iteration at which
 * it first broke. `step` must draw ALL randomness from the supplied rng, so a
 * given seed reproduces the exact run (reproducible fuzzing). */
typedef void (*fuzz_step_fn)(void *ctx, struct rng *r);
typedef int  (*fuzz_check_fn)(void *ctx); /* 0 = invariant holds */
long fuzz_run(uint64_t seed, unsigned iters, fuzz_step_fn step,
              fuzz_check_fn check, void *ctx);

/* ---- metric counters (observability) ---- */
#define METRIC_MAX 8
struct metric_set {
    const char *name[METRIC_MAX];
    uint64_t    value[METRIC_MAX];
    unsigned    n;
};
void     metrics_init(struct metric_set *ms);
int      metric_register(struct metric_set *ms, const char *name); /* index, or -1 if full */
void     metric_add(struct metric_set *ms, int idx, uint64_t delta);
uint64_t metric_get(const struct metric_set *ms, int idx);

/* ---- kernel glue (excluded from the host build by VALIDATE_HOST_TEST) ---- */
void validate_init(void);
void validate_selftest(void);

#endif /* TURRPO_VALIDATE_H */
