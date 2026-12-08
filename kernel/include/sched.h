/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#ifndef TURRPO_SCHED_H
#define TURRPO_SCHED_H

#include <stdint.h>

enum thread_state {
    THREAD_READY = 0, /* runnable, waiting in the ready queue */
    THREAD_RUNNING,   /* currently on a CPU */
    THREAD_BLOCKED,   /* not runnable (unused for now) */
    THREAD_EXITED     /* finished; never scheduled again */
};

struct thread {
    /* Saved kernel stack pointer. MUST be the first field: the context switch
     * takes a pointer to it. Everything above the saved SP is the thread's own
     * kernel stack. */
    uint64_t rsp;

    enum thread_state state;
    uint64_t tid;
    const char *name;

    uint64_t run_count;        /* times dispatched onto the CPU (fairness) */
    uint32_t slice_remaining;  /* ticks left before preemption */

    void (*entry)(void *);
    void *arg;

    uint8_t *stack;            /* owning stack allocation (for a future reaper) */
    uint64_t stack_size;

    struct thread *qnext;      /* intrusive ready-queue link */
};

/* Ticks a thread runs before it is preempted (~50 ms at the 100 Hz tick). */
#define SCHED_DEFAULT_SLICE 5u

/* FIFO ready queue. Round-robin falls out of push-to-tail / pop-from-head. */
struct sched_rq {
    struct thread *head;
    struct thread *tail;
};

/* ---- architecture-neutral policy (kernel/core/sched.c) ---- */

void sched_rq_init(struct sched_rq *rq);
int  sched_rq_empty(const struct sched_rq *rq);
void sched_rq_push(struct sched_rq *rq, struct thread *t); /* to tail */
struct thread *sched_rq_pop(struct sched_rq *rq);          /* from head, or NULL */

/* Monotonic thread-id source; 0 is reserved for the idle thread. */
uint64_t sched_alloc_tid(void);

/* Charge one tick to `t`. Returns non-zero when its slice is spent (and resets
 * the slice), meaning the caller should preempt. */
int sched_account_tick(struct thread *t);

/* ---- x86_64 driver (kernel/arch/x86_64/thread.c), kernel build only ---- */

void sched_init(void);
struct thread *thread_create(void (*entry)(void *), void *arg, const char *name);
void thread_yield(void);
__attribute__((noreturn)) void thread_exit(void);

/* Boot self-test: run several kernel threads under timer preemption and verify
 * fair scheduling and spinlock-protected shared state. Prints [SCHED][SELFTEST]
 * PASS or FAIL, and leaves interrupts disabled. */
void sched_selftest(void);

#endif /* TURRPO_SCHED_H */
