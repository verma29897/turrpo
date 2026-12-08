/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "sched.h"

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

static struct thread mk(uint64_t tid)
{
    struct thread t;
    for (unsigned i = 0; i < sizeof t; ++i) ((char *)&t)[i] = 0;
    t.tid = tid;
    t.state = THREAD_READY;
    t.slice_remaining = SCHED_DEFAULT_SLICE;
    return t;
}

static void test_rq_fifo(void)
{
    printf("[test] ready queue is FIFO\n");
    struct sched_rq rq;
    sched_rq_init(&rq);
    CHECK(sched_rq_empty(&rq), "new queue is empty");
    CHECK(sched_rq_pop(&rq) == NULL, "pop of empty queue is NULL");

    struct thread a = mk(1), b = mk(2), c = mk(3);
    sched_rq_push(&rq, &a);
    sched_rq_push(&rq, &b);
    sched_rq_push(&rq, &c);
    CHECK(!sched_rq_empty(&rq), "queue non-empty after pushes");
    CHECK(sched_rq_pop(&rq) == &a, "first out is first in (a)");
    CHECK(sched_rq_pop(&rq) == &b, "then b");
    CHECK(sched_rq_pop(&rq) == &c, "then c");
    CHECK(sched_rq_empty(&rq), "empty again");
    CHECK(sched_rq_pop(&rq) == NULL, "pop after drain is NULL");
}

static void test_rq_single(void)
{
    printf("[test] single-element push/pop and tail reset\n");
    struct sched_rq rq;
    sched_rq_init(&rq);
    struct thread a = mk(1);
    sched_rq_push(&rq, &a);
    CHECK(sched_rq_pop(&rq) == &a, "single element returned");
    CHECK(sched_rq_empty(&rq), "empty after single pop");
    /* Pushing again must still work (tail was reset to NULL on drain). */
    struct thread b = mk(2);
    sched_rq_push(&rq, &b);
    CHECK(sched_rq_pop(&rq) == &b, "reuse after drain works");
}

static void test_round_robin_fairness(void)
{
    printf("[test] round-robin rotation is fair\n");
    /* Model the scheduler's rotation: pop the head to run it, push it back to
     * the tail when its slice ends. Over N*rounds dispatches, each of N threads
     * should run exactly `rounds` times. */
    enum { N = 4, ROUNDS = 25 };
    struct sched_rq rq;
    sched_rq_init(&rq);
    struct thread t[N];
    int runs[N] = { 0 };
    for (int i = 0; i < N; ++i) {
        t[i] = mk((uint64_t)(i + 1));
        sched_rq_push(&rq, &t[i]);
    }
    for (int d = 0; d < N * ROUNDS; ++d) {
        struct thread *cur = sched_rq_pop(&rq);
        CHECK(cur != NULL, "a thread is always available");
        if (!cur) break;
        runs[cur->tid - 1]++;
        sched_rq_push(&rq, cur); /* requeue at tail */
    }
    int fair = 1;
    for (int i = 0; i < N; ++i)
        if (runs[i] != ROUNDS) fair = 0;
    CHECK(fair, "every thread ran exactly ROUNDS times");
}

static void test_tid_monotonic(void)
{
    printf("[test] tid allocation is monotonic and nonzero\n");
    uint64_t a = sched_alloc_tid();
    uint64_t b = sched_alloc_tid();
    uint64_t c = sched_alloc_tid();
    CHECK(a >= 1, "tids start at 1 (0 is idle)");
    CHECK(b == a + 1 && c == b + 1, "tids increase by one");
}

static void test_slice_accounting(void)
{
    printf("[test] time-slice accounting preempts on expiry\n");
    struct thread t = mk(1);
    t.slice_remaining = SCHED_DEFAULT_SLICE;
    /* The first (SLICE-1) ticks do not preempt; the SLICE-th does and resets. */
    for (unsigned i = 0; i < SCHED_DEFAULT_SLICE - 1; ++i)
        CHECK(sched_account_tick(&t) == 0, "no preempt before slice is spent");
    CHECK(sched_account_tick(&t) == 1, "preempt when slice is spent");
    CHECK(t.slice_remaining == SCHED_DEFAULT_SLICE, "slice resets after preempt");
    /* And it repeats on the next cycle. */
    for (unsigned i = 0; i < SCHED_DEFAULT_SLICE - 1; ++i)
        CHECK(sched_account_tick(&t) == 0, "no preempt in second cycle");
    CHECK(sched_account_tick(&t) == 1, "preempt again next cycle");
}

int main(void)
{
    test_rq_fifo();
    test_rq_single();
    test_round_robin_fairness();
    test_tid_monotonic();
    test_slice_accounting();

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    if (g_failures) { printf("RESULT: FAIL\n"); return 1; }
    printf("RESULT: PASS\n");
    return 0;
}
