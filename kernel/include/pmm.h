/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#ifndef TURRPO_PMM_H
#define TURRPO_PMM_H

#include <stdint.h>
#include <stddef.h>

#define PMM_PAGE_SIZE 4096ULL
/* Allocation-failure sentinel. Frame 0 is always reserved, so a successful
 * allocation never returns physical address 0. */
#define PMM_NULL 0ULL

enum pmm_result {
    PMM_OK = 0,
    PMM_ERR_NULL,        /* address was 0 */
    PMM_ERR_ALIGN,       /* address not page-aligned */
    PMM_ERR_RANGE,       /* address outside the managed range */
    PMM_ERR_DOUBLE_FREE, /* frame was already free */
    PMM_ERR_RESERVED,    /* frame is reserved and never allocatable */
    PMM_ERR_NOMEM,       /* init: no usable region large enough for the bitmap */
    PMM_ERR_EMPTY        /* init: no usable memory at all */
};

/* A physical memory region as reported by the boot protocol (or a test). */
struct pmm_region {
    uint64_t base;
    uint64_t length;
    int      usable; /* non-zero: frames fully inside this region may be allocated */
};

struct pmm_stats {
    uint64_t total_pages;    /* frames spanned by the bitmap (0 .. highest) */
    uint64_t free_pages;     /* currently allocatable */
    uint64_t used_pages;     /* currently allocated (excludes reserved) */
    uint64_t reserved_pages; /* never allocatable (holes, reserved, bitmap, frame 0) */
    uint64_t highest_addr;   /* one past the highest managed byte */
    uint64_t bitmap_phys;    /* physical address of the bitmap storage */
    uint64_t bitmap_bytes;   /* size of ONE bitmap; the backing store holds two */
};

struct pmm {
    uint8_t *used;        /* 1 bit/frame: set => allocated or reserved */
    uint8_t *reserved;    /* 1 bit/frame: set => never allocatable */
    uint64_t frame_count;
    uint64_t hhdm_offset; /* physical -> virtual offset for bitmap access */
    uint64_t next_hint;   /* next-fit search cursor for single-page allocation */
    int      initialized;
    struct pmm_stats stats;
};

/* Build the allocator from a region list. Returns PMM_OK on success. The
 * bitmap is placed inside the largest usable region and self-reserved. */
enum pmm_result pmm_init(struct pmm *pmm, const struct pmm_region *regions,
                         uint64_t region_count, uint64_t hhdm_offset);

/* Allocate a single frame. Returns its physical address, or PMM_NULL. */
uint64_t pmm_alloc_page(struct pmm *pmm);

/* Allocate `count` physically-contiguous frames (first-fit). Returns the base
 * physical address, or PMM_NULL if no run is large enough. */
uint64_t pmm_alloc_pages(struct pmm *pmm, uint64_t count);

/* Release a single frame. Validates alignment, range, reserved status, and
 * detects double-free. */
enum pmm_result pmm_free_page(struct pmm *pmm, uint64_t phys);

/* Release `count` contiguous frames. All frames are validated before any is
 * released, so an invalid range frees nothing. */
enum pmm_result pmm_free_pages(struct pmm *pmm, uint64_t phys, uint64_t count);

struct pmm_stats pmm_get_stats(const struct pmm *pmm);

/* Human-readable form of a pmm_result, for diagnostics. */
const char *pmm_strerror(enum pmm_result r);

#endif /* TURRPO_PMM_H */
