/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "sched.h"

void sched_rq_init(struct sched_rq *rq)
{
    rq->head = 0;
    rq->tail = 0;
}

int sched_rq_empty(const struct sched_rq *rq)
{
    return rq->head == 0;
}

void sched_rq_push(struct sched_rq *rq, struct thread *t)
{
    t->qnext = 0;
    if (rq->tail)
        rq->tail->qnext = t;
    else
        rq->head = t;
    rq->tail = t;
}

struct thread *sched_rq_pop(struct sched_rq *rq)
{
    struct thread *t = rq->head;
    if (!t)
        return 0;
    rq->head = t->qnext;
    if (!rq->head)
        rq->tail = 0;
    t->qnext = 0;
    return t;
}

uint64_t sched_alloc_tid(void)
{
    static uint64_t next_tid = 1; /* 0 is the idle thread */
    return next_tid++;
}

int sched_account_tick(struct thread *t)
{
    if (t->slice_remaining > 0)
        t->slice_remaining--;
    if (t->slice_remaining == 0) {
        t->slice_remaining = SCHED_DEFAULT_SLICE;
        return 1; /* slice spent: preempt */
    }
    return 0;
}
