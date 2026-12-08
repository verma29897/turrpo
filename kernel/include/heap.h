/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#ifndef TURRPO_HEAP_H
#define TURRPO_HEAP_H

#include <stdint.h>
#include "pmm.h"

#define HEAP_NUM_CLASSES 8 /* 16, 32, 64, 128, 256, 512, 1024, 2048 */

struct heap_stats {
    uint64_t live;          /* allocations currently outstanding */
    uint64_t total_alloc;   /* cumulative successful allocations */
    uint64_t total_free;    /* cumulative successful frees */
    uint64_t bytes_live;    /* usable bytes currently handed out */
    uint64_t slab_pages;    /* frames held for small-object slabs (retained) */
    uint64_t large_pages;   /* frames held by live large allocations */
    uint64_t double_frees;  /* frees rejected as already-free */
    uint64_t invalid_frees; /* frees rejected as not-a-heap-pointer */
};

struct heap {
    struct pmm       *pmm;
    uint64_t          hhdm;
    void             *freelist[HEAP_NUM_CLASSES];
    struct heap_stats stats;
    int               initialized;
};

/* Core API (explicit heap; host-testable). */
void  heap_create(struct heap *h, struct pmm *pmm, uint64_t hhdm);
void *heap_alloc(struct heap *h, uint64_t size);
void *heap_zalloc(struct heap *h, uint64_t size);
void *heap_realloc(struct heap *h, void *ptr, uint64_t size);
void  heap_free(struct heap *h, void *ptr);
struct heap_stats heap_get_stats(const struct heap *h);

/* Kernel-global heap: heap_init sets it up and runs a boot self-test. */
void  heap_init(struct pmm *pmm, uint64_t hhdm);
void *kmalloc(uint64_t size);
void *kzalloc(uint64_t size);
void *krealloc(void *ptr, uint64_t size);
void  kfree(void *ptr);

#endif /* TURRPO_HEAP_H */
