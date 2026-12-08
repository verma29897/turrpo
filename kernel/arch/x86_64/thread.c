/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "sched.h"
#include "spinlock.h"
#include "timer.h"
#include "heap.h"
#include "serial.h"
#include <stdint.h>

/* From switch.S. */
extern void context_switch(uint64_t *save_rsp, uint64_t load_rsp);
extern void thread_trampoline(void);

/* 16 KiB per-thread kernel stack: holds the thread's work plus, when preempted,
 * the interrupt frame and the scheduler call chain. kmalloc's large path returns
 * 16-byte-aligned storage, and the size is a multiple of 16, so the stack top is
 * 16-aligned as the context-switch frame math requires. */
#define THREAD_STACK_SIZE 0x4000u

struct percpu {
    uint32_t cpu_id;
    struct thread *current;
    struct thread *idle;
    uint64_t resched_count;
};

static struct percpu g_cpu0;
static struct sched_rq g_rq;
static struct thread g_idle;

static struct percpu *this_cpu(void) { return &g_cpu0; }

static void put_dec(uint64_t v)
{
    char buf[21];
    unsigned i = 20;
    buf[20] = '\0';
    if (v == 0) { serial_write("0"); return; }
    while (v) { buf[--i] = (char)('0' + (v % 10)); v /= 10; }
    serial_write(&buf[i]);
}

static inline uint64_t irq_save(void)
{
    uint64_t f;
    __asm__ volatile ("pushfq; popq %0; cli" : "=r"(f) :: "memory");
    return f;
}
static inline void irq_restore(uint64_t f)
{
    __asm__ volatile ("pushq %0; popfq" :: "r"(f) : "memory", "cc");
}

/* Pick the next thread and switch to it. Must be called with interrupts
 * disabled. Returns (on a later dispatch) in the context of the thread that
 * called it. Idle runs only when no other thread is ready. */
static void schedule_locked(void)
{
    struct percpu *c = this_cpu();
    struct thread *prev = c->current;
    struct thread *next;

    if (prev->state == THREAD_RUNNING && prev != c->idle) {
        prev->state = THREAD_READY;
        sched_rq_push(&g_rq, prev);
    }

    next = sched_rq_pop(&g_rq);
    if (!next)
        next = c->idle;

    next->state = THREAD_RUNNING;
    if (next == prev)
        return;

    next->run_count++;
    c->current = next;
    c->resched_count++;
    context_switch(&prev->rsp, next->rsp);
}

void sched_init(void)
{
    sched_rq_init(&g_rq);

    g_idle.rsp = 0; /* filled in by the first switch away from idle */
    g_idle.state = THREAD_RUNNING;
    g_idle.tid = 0;
    g_idle.name = "idle";
    g_idle.run_count = 0;
    g_idle.slice_remaining = SCHED_DEFAULT_SLICE;
    g_idle.qnext = 0;
    g_idle.stack = 0;

    g_cpu0.cpu_id = 0;
    g_cpu0.current = &g_idle;
    g_cpu0.idle = &g_idle;
    g_cpu0.resched_count = 0;

    serial_write("[SCHED] round-robin scheduler ready (boot CPU, PIT-driven preemption)\r\n");
}

struct thread *thread_create(void (*entry)(void *), void *arg, const char *name)
{
    struct thread *t = kzalloc(sizeof *t);
    if (!t)
        return 0;
    uint8_t *stk = kmalloc(THREAD_STACK_SIZE);
    if (!stk) {
        kfree(t);
        return 0;
    }

    t->state = THREAD_READY;
    t->tid = sched_alloc_tid();
    t->name = name;
    t->run_count = 0;
    t->slice_remaining = SCHED_DEFAULT_SLICE;
    t->entry = entry;
    t->arg = arg;
    t->stack = stk;
    t->stack_size = THREAD_STACK_SIZE;

    /* Seed the stack so the first context_switch restores r12=entry, r13=arg and
     * "returns" into thread_trampoline. Order mirrors the pops in switch.S. */
    uint64_t *sp = (uint64_t *)(stk + THREAD_STACK_SIZE); /* 16-aligned top */
    *--sp = (uint64_t)thread_trampoline; /* return address */
    *--sp = 0;                           /* rbp */
    *--sp = 0;                           /* rbx */
    *--sp = (uint64_t)entry;             /* r12 */
    *--sp = (uint64_t)arg;               /* r13 */
    *--sp = 0;                           /* r14 */
    *--sp = 0;                           /* r15 */
    t->rsp = (uint64_t)sp;

    uint64_t f = irq_save();
    sched_rq_push(&g_rq, t);
    irq_restore(f);
    return t;
}

void thread_yield(void)
{
    uint64_t f = irq_save();
    schedule_locked();
    irq_restore(f);
}

__attribute__((noreturn)) void thread_exit(void)
{
    irq_save(); /* never restored: this call does not return */
    struct thread *t = this_cpu()->current;
    t->state = THREAD_EXITED;
    /* The TCB and stack are intentionally leaked: we are running on this very
     * stack, so it cannot be freed here. A reaper would reclaim exited threads
     * later. */
    schedule_locked();
    for (;;)
        __asm__ volatile ("hlt");
}

/* ---- preemption hook, fired from the PIT IRQ0 handler (interrupts off, PIC
 * already acknowledged by the dispatcher, so switching away is safe) ---- */

static volatile int g_sched_active;
static volatile uint64_t g_preemptions;

static void sched_timer_tick(void)
{
    if (!g_sched_active)
        return;
    struct thread *cur = this_cpu()->current;
    if (sched_account_tick(cur)) {
        g_preemptions++;
        schedule_locked();
    }
}

/* ---- boot self-test: several CPU-bound kernel threads under preemption ---- */

#define SCHED_TEST_WORKERS 3u
#define SCHED_TEST_ITERS   1000u

struct worker_ctx {
    uint64_t iters;
    uint64_t local;
};

static struct worker_ctx g_wctx[SCHED_TEST_WORKERS];
static struct thread *g_workers[SCHED_TEST_WORKERS];
static spinlock_t g_counter_lock = SPINLOCK_INIT;
static volatile uint64_t g_shared_counter;
static volatile uint32_t g_completed;

static void burn(void)
{
    for (volatile uint32_t i = 0; i < 2000u; i++) { }
}

static void worker_fn(void *arg)
{
    struct worker_ctx *w = arg;
    struct thread *me = this_cpu()->current;

    /* Counted, lock-protected work: on a single CPU a preemption landing between
     * the load and store of g_shared_counter++ would lose an update, so an exact
     * final total is evidence the spinlock held across preemptions. */
    for (uint64_t i = 0; i < w->iters; i++) {
        uint64_t f;
        spin_lock_irqsave(&g_counter_lock, &f);
        g_shared_counter++;
        spin_unlock_irqrestore(&g_counter_lock, f);
        w->local++;
        burn();
    }

    /* Prove preemption, timing-independently: this thread never yields
     * voluntarily, so its run_count only grows when the timer preempts it and it
     * is later re-dispatched. Spin until that has happened a few times. */
    while (*(volatile uint64_t *)&me->run_count < 3u)
        burn();

    uint64_t f;
    spin_lock_irqsave(&g_counter_lock, &f);
    g_completed++;
    spin_unlock_irqrestore(&g_counter_lock, f);
    /* return -> thread_trampoline -> thread_exit */
}

void sched_selftest(void)
{
    g_shared_counter = 0;
    g_completed = 0;
    g_preemptions = 0;

    for (uint32_t i = 0; i < SCHED_TEST_WORKERS; i++) {
        g_wctx[i].iters = SCHED_TEST_ITERS;
        g_wctx[i].local = 0;
        g_workers[i] = thread_create(worker_fn, &g_wctx[i], "worker");
        if (!g_workers[i]) {
            serial_write("[SCHED][SELFTEST] FAIL: thread_create\r\n");
            return;
        }
    }

    g_sched_active = 1;
    timer_set_tick_callback(sched_timer_tick);

    /* Hand the CPU to the workers. Idle (this context) is re-selected only once
     * every worker has exited and the ready queue is empty. */
    thread_yield();

    g_sched_active = 0;
    timer_set_tick_callback(0);

    int ok = 1;
    uint64_t expected = (uint64_t)SCHED_TEST_WORKERS * SCHED_TEST_ITERS;
    if (g_completed != SCHED_TEST_WORKERS) ok = 0;
    if (g_shared_counter != expected) ok = 0;
    if (g_preemptions == 0) ok = 0;
    for (uint32_t i = 0; i < SCHED_TEST_WORKERS; i++) {
        if (g_workers[i]->state != THREAD_EXITED) ok = 0;
        if (g_wctx[i].local != SCHED_TEST_ITERS) ok = 0;
        if (g_workers[i]->run_count < 3u) ok = 0; /* was preempted and resumed */
    }

    if (ok) {
        serial_write("[SCHED][SELFTEST] PASS: ");
        put_dec(SCHED_TEST_WORKERS);
        serial_write(" threads fair, shared_counter=");
        put_dec(g_shared_counter);
        serial_write(", preemptions=");
        put_dec(g_preemptions);
        serial_write("\r\n");
    } else {
        serial_write("[SCHED][SELFTEST] FAIL: completed=");
        put_dec(g_completed);
        serial_write(" shared=");
        put_dec(g_shared_counter);
        serial_write(" expected=");
        put_dec(expected);
        serial_write(" preemptions=");
        put_dec(g_preemptions);
        serial_write("\r\n");
    }

    /* Leave interrupts disabled so the subsequent safe halt stays clean. */
    __asm__ volatile ("cli" ::: "memory");
}
