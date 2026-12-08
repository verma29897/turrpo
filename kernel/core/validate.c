/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "validate.h"

/* ---- deterministic PRNG (xorshift64) ---- */

void rng_seed(struct rng *r, uint64_t seed)
{
    /* Avoid the all-zero state, which xorshift cannot leave. */
    r->s = seed ? seed : 0x9E3779B97F4A7C15ull;
}

uint64_t rng_next(struct rng *r)
{
    uint64_t x = r->s;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    r->s = x;
    return x;
}

uint32_t rng_below(struct rng *r, uint32_t n)
{
    if (n == 0) return 0;
    return (uint32_t)(rng_next(r) % n);
}

/* ---- fault injection ---- */

void fault_arm(struct fault_point *fp, uint64_t fail_after, uint64_t fail_times)
{
    fp->armed = 1;
    fp->fail_after = fail_after;
    fp->fail_times = fail_times;
    fp->calls = 0;
    fp->injected = 0;
}

void fault_disarm(struct fault_point *fp)
{
    fp->armed = 0;
}

int fault_should_fail(struct fault_point *fp)
{
    fp->calls++;
    if (!fp->armed)
        return 0;
    uint64_t idx = fp->calls - 1;                 /* 0-based call index */
    if (idx < fp->fail_after)
        return 0;                                 /* still in the success prefix */
    if (fp->fail_times != 0 && fp->injected >= fp->fail_times)
        return 0;                                 /* injection window exhausted */
    fp->injected++;
    return 1;
}

/* ---- property-based fuzz driver ---- */

long fuzz_run(uint64_t seed, unsigned iters, fuzz_step_fn step,
              fuzz_check_fn check, void *ctx)
{
    if (!step || !check)
        return -1;
    struct rng r;
    rng_seed(&r, seed);
    for (unsigned i = 0; i < iters; ++i) {
        step(ctx, &r);
        if (check(ctx) != 0)
            return (long)i; /* invariant broke at this iteration */
    }
    return -1; /* held throughout */
}

/* ---- metric counters ---- */

void metrics_init(struct metric_set *ms)
{
    if (!ms) return;
    for (unsigned i = 0; i < METRIC_MAX; ++i) {
        ms->name[i] = 0;
        ms->value[i] = 0;
    }
    ms->n = 0;
}

int metric_register(struct metric_set *ms, const char *name)
{
    if (!ms || ms->n >= METRIC_MAX)
        return -1;
    int idx = (int)ms->n++;
    ms->name[idx] = name;
    ms->value[idx] = 0;
    return idx;
}

void metric_add(struct metric_set *ms, int idx, uint64_t delta)
{
    if (!ms || idx < 0 || (unsigned)idx >= ms->n)
        return;
    ms->value[idx] += delta;
}

uint64_t metric_get(const struct metric_set *ms, int idx)
{
    if (!ms || idx < 0 || (unsigned)idx >= ms->n)
        return 0;
    return ms->value[idx];
}

/* ===================================================================== */
/* Kernel glue: a reproducible soak test that drives the live capability   */
/* engine through tens of thousands of randomized operations while         */
/* asserting its invariants, plus a fault-injection demonstration. Excluded */
/* from the host build by VALIDATE_HOST_TEST.                               */
/* ===================================================================== */
#ifndef VALIDATE_HOST_TEST

#include "serial.h"
#include "cap.h"

/* A capability-engine fuzz context: one object, one capability space churned by
 * random install/derive/revoke/delete operations. The invariant: no capability
 * ever carries a right outside the object's ceiling (the engine clamps on
 * install and rejects amplification on derive), and the occupancy accounting
 * stays consistent. A fingerprint over every operation makes runs comparable. */
struct capfuzz {
    struct cap_registry reg;
    struct cap_space    sp;
    int                 oref;
    uint32_t            ceiling;
    uint64_t            trace;      /* order-sensitive fingerprint of the run */
    uint64_t            ops;        /* operations attempted */
};

static cap_handle cf_handle(struct cap_space *sp, unsigned idx)
{
    return ((cap_handle)idx << 16) | (cap_handle)sp->slots[idx].slot_gen;
}

/* Pick a random occupied slot; returns 0 if the space is empty. */
static int cf_pick(struct capfuzz *c, struct rng *r, unsigned *out)
{
    unsigned occ[CAP_SPACE_SLOTS];
    unsigned n = 0;
    for (unsigned i = 0; i < CAP_SPACE_SLOTS; ++i)
        if (c->sp.slots[i].obj_type != CAP_OBJ_NULL)
            occ[n++] = i;
    if (n == 0)
        return 0;
    *out = occ[rng_below(r, n)];
    return 1;
}

static void capfuzz_step(void *vctx, struct rng *r)
{
    struct capfuzz *c = (struct capfuzz *)vctx;
    unsigned op = rng_below(r, 5);
    uint32_t rights = rng_next(r) & CAP_RIGHTS_ALL;
    c->trace = c->trace * 1099511628211ull + ((uint64_t)op << 8) + rights;
    c->ops++;

    unsigned idx;
    cap_handle out;
    switch (op) {
    case 0: /* fallthrough: bias toward installs so the space stays populated */
    case 1:
        cap_install(&c->sp, c->oref, rights, 0);
        break;
    case 2:
        if (cf_pick(c, r, &idx))
            cap_derive(&c->sp, cf_handle(&c->sp, idx), rights, &out);
        break;
    case 3:
        if (cf_pick(c, r, &idx))
            cap_revoke(&c->sp, cf_handle(&c->sp, idx));
        break;
    default:
        if (cf_pick(c, r, &idx))
            cap_delete(&c->sp, cf_handle(&c->sp, idx));
        break;
    }
}

static int capfuzz_check(void *vctx)
{
    struct capfuzz *c = (struct capfuzz *)vctx;
    unsigned counted = 0;
    for (unsigned i = 0; i < CAP_SPACE_SLOTS; ++i) {
        struct cap_slot *s = &c->sp.slots[i];
        if (s->obj_type == CAP_OBJ_NULL)
            continue;
        counted++;
        if (s->rights & ~c->ceiling)
            return 1; /* amplification: a right outside the object ceiling */
        if (s->slot_gen == 0)
            return 1; /* a live slot must have a non-zero generation */
    }
    if (counted != c->sp.in_use)
        return 1; /* occupancy accounting drifted */
    return 0;
}

static struct capfuzz g_capfuzz;

static void put_dec(uint64_t v)
{
    char buf[21];
    unsigned i = 20;
    buf[20] = '\0';
    if (v == 0) { serial_write("0"); return; }
    while (v) { buf[--i] = (char)('0' + (v % 10)); v /= 10; }
    serial_write(&buf[i]);
}

#define VALIDATE_FUZZ_ITERS 20000u
#define VALIDATE_FUZZ_SEED  0xC0FFEEULL

static void capfuzz_reset(struct capfuzz *c)
{
    cap_registry_init(&c->reg);
    cap_space_init(&c->sp, &c->reg);
    c->ceiling = CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT |
                 CAP_RIGHT_DERIVE | CAP_RIGHT_REVOKE;
    c->oref = cap_object_create(&c->reg, CAP_OBJ_TEST, 1, 0, c->ceiling);
    c->trace = 1469598103934665603ull;
    c->ops = 0;
}

void validate_selftest(void)
{
    int ok = 1;

    /* 1. Fault injection: arm a point to fail exactly the 3rd of a run of calls,
     *    and confirm precisely that call fails and the rest succeed. */
    struct fault_point fp;
    fault_arm(&fp, 2, 1); /* two successes, then one failure */
    int pattern[5];
    for (int i = 0; i < 5; ++i)
        pattern[i] = fault_should_fail(&fp);
    if (!(pattern[0] == 0 && pattern[1] == 0 && pattern[2] == 1 &&
          pattern[3] == 0 && pattern[4] == 0))
        ok = 0;
    if (fp.injected != 1)
        ok = 0;

    /* 2. Deterministic soak of the live capability engine. */
    capfuzz_reset(&g_capfuzz);
    long bad = fuzz_run(VALIDATE_FUZZ_SEED, VALIDATE_FUZZ_ITERS,
                        capfuzz_step, capfuzz_check, &g_capfuzz);
    if (bad != -1)
        ok = 0; /* an invariant broke at iteration `bad` */
    uint64_t trace1 = g_capfuzz.trace;
    uint64_t ops1 = g_capfuzz.ops;

    /* 3. Reproducibility: the same seed reproduces the exact run. */
    capfuzz_reset(&g_capfuzz);
    long bad2 = fuzz_run(VALIDATE_FUZZ_SEED, VALIDATE_FUZZ_ITERS,
                         capfuzz_step, capfuzz_check, &g_capfuzz);
    if (bad2 != -1)
        ok = 0;
    if (g_capfuzz.trace != trace1 || g_capfuzz.ops != ops1)
        ok = 0; /* non-deterministic: same seed diverged */

    if (ok) {
        serial_write("[VALIDATE][SELFTEST] PASS: fault injection exact, ");
        put_dec(ops1);
        serial_write(" fuzz ops deterministic, 0 invariant violations (trace=0x");
        /* print trace as hex for a human-visible run fingerprint */
        char hx[17];
        hx[16] = '\0';
        for (int i = 15; i >= 0; --i) {
            unsigned nyb = (unsigned)((trace1 >> (i * 4)) & 0xf);
            hx[15 - i] = (char)(nyb < 10 ? '0' + nyb : 'a' + (nyb - 10));
        }
        serial_write(hx);
        serial_write(")\r\n");
    } else {
        serial_write("[VALIDATE][SELFTEST] FAIL\r\n");
    }
}

void validate_init(void)
{
    serial_write("[VALIDATE] Running production-validation self-checks "
                 "(fault injection + deterministic fuzz soak)\r\n");
    validate_selftest();
}

#endif /* VALIDATE_HOST_TEST */
