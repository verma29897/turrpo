/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "pmm.h"

static inline uint64_t div_up(uint64_t a, uint64_t b) { return (a + b - 1) / b; }

static inline void bit_set(uint8_t *bm, uint64_t i)
{
    bm[i >> 3] |= (uint8_t)(1u << (i & 7u));
}
static inline void bit_clear(uint8_t *bm, uint64_t i)
{
    bm[i >> 3] &= (uint8_t)~(1u << (i & 7u));
}
static inline int bit_test(const uint8_t *bm, uint64_t i)
{
    return (int)((bm[i >> 3] >> (i & 7u)) & 1u);
}

static void bitmap_fill(uint8_t *bm, uint64_t bytes, uint8_t value)
{
    for (uint64_t i = 0; i < bytes; ++i) bm[i] = value;
}

enum pmm_result pmm_init(struct pmm *pmm, const struct pmm_region *regions,
                         uint64_t region_count, uint64_t hhdm_offset)
{
    pmm->used = 0;
    pmm->reserved = 0;
    pmm->frame_count = 0;
    pmm->hhdm_offset = hhdm_offset;
    pmm->next_hint = 0;
    pmm->initialized = 0;
    pmm->stats.total_pages = 0;
    pmm->stats.free_pages = 0;
    pmm->stats.used_pages = 0;
    pmm->stats.reserved_pages = 0;
    pmm->stats.highest_addr = 0;
    pmm->stats.bitmap_phys = 0;
    pmm->stats.bitmap_bytes = 0;

    /* Pass 1: find the highest managed address and whether any RAM is usable. */
    uint64_t highest = 0;
    int any_usable = 0;
    for (uint64_t i = 0; i < region_count; ++i) {
        if (regions[i].length == 0) continue;
        uint64_t end = regions[i].base + regions[i].length;
        if (end > highest) highest = end;
        if (regions[i].usable) any_usable = 1;
    }
    if (highest == 0 || !any_usable) return PMM_ERR_EMPTY;

    uint64_t frame_count = div_up(highest, PMM_PAGE_SIZE);
    uint64_t bitmap_bytes = div_up(frame_count, 8);
    uint64_t store_bytes = bitmap_bytes * 2; /* used + reserved, laid out together */

    /* Pass 2: host both bitmaps in the largest usable region that fits them. */
    uint64_t store_base = 0;
    uint64_t best_len = 0;
    int found = 0;
    for (uint64_t i = 0; i < region_count; ++i) {
        if (!regions[i].usable) continue;
        if (regions[i].length < store_bytes) continue;
        if (!found || regions[i].length > best_len) {
            store_base = regions[i].base;
            best_len = regions[i].length;
            found = 1;
        }
    }
    if (!found) return PMM_ERR_NOMEM;

    uint8_t *used = (uint8_t *)(uintptr_t)(hhdm_offset + store_base);
    uint8_t *reserved = used + bitmap_bytes;

    /* Everything is reserved until a usable region clears it. Trailing bits in
     * the final byte (beyond frame_count) stay set and are never scanned. */
    bitmap_fill(used, bitmap_bytes, 0xFF);
    bitmap_fill(reserved, bitmap_bytes, 0xFF);

    pmm->used = used;
    pmm->reserved = reserved;
    pmm->frame_count = frame_count;

    /* Release only frames that lie *entirely* within a usable region, so a
     * frame straddling a usable/reserved boundary is never handed out. */
    for (uint64_t i = 0; i < region_count; ++i) {
        if (!regions[i].usable || regions[i].length == 0) continue;
        uint64_t first = div_up(regions[i].base, PMM_PAGE_SIZE);
        uint64_t end = regions[i].base + regions[i].length;
        uint64_t last_plus = end / PMM_PAGE_SIZE; /* exclusive */
        for (uint64_t f = first; f < last_plus && f < frame_count; ++f) {
            bit_clear(used, f);
            bit_clear(reserved, f);
        }
    }

    /* Reserve the bitmap's own storage (round outward to whole frames). */
    uint64_t b_first = store_base / PMM_PAGE_SIZE;
    uint64_t b_last_plus = div_up(store_base + store_bytes, PMM_PAGE_SIZE);
    for (uint64_t f = b_first; f < b_last_plus && f < frame_count; ++f) {
        bit_set(used, f);
        bit_set(reserved, f);
    }

    /* Reserve frame 0 so a valid allocation never returns PMM_NULL. */
    bit_set(used, 0);
    bit_set(reserved, 0);

    /* Recount from the bitmaps: authoritative baseline for the invariant. */
    uint64_t freec = 0, usedc = 0, resc = 0;
    for (uint64_t f = 0; f < frame_count; ++f) {
        if (bit_test(reserved, f)) resc++;
        else if (bit_test(used, f)) usedc++;
        else freec++;
    }

    pmm->stats.total_pages = frame_count;
    pmm->stats.free_pages = freec;
    pmm->stats.used_pages = usedc;
    pmm->stats.reserved_pages = resc;
    pmm->stats.highest_addr = highest;
    pmm->stats.bitmap_phys = store_base;
    pmm->stats.bitmap_bytes = bitmap_bytes;
    pmm->next_hint = 0;
    pmm->initialized = 1;
    return PMM_OK;
}

uint64_t pmm_alloc_page(struct pmm *pmm)
{
    if (!pmm->initialized) return PMM_NULL;
    uint64_t n = pmm->frame_count;
    for (uint64_t scanned = 0; scanned < n; ++scanned) {
        uint64_t f = pmm->next_hint + scanned;
        if (f >= n) f -= n; /* wrap; f < 2n, one subtraction suffices */
        if (!bit_test(pmm->used, f)) {
            bit_set(pmm->used, f);
            pmm->stats.used_pages++;
            pmm->stats.free_pages--;
            pmm->next_hint = (f + 1 >= n) ? 0 : f + 1;
            return f * PMM_PAGE_SIZE;
        }
    }
    return PMM_NULL;
}

uint64_t pmm_alloc_pages(struct pmm *pmm, uint64_t count)
{
    if (!pmm->initialized || count == 0) return PMM_NULL;
    if (count == 1) return pmm_alloc_page(pmm);

    uint64_t n = pmm->frame_count;
    uint64_t run = 0, start = 0;
    for (uint64_t f = 0; f < n; ++f) {
        if (!bit_test(pmm->used, f)) {
            if (run == 0) start = f;
            if (++run == count) {
                for (uint64_t k = 0; k < count; ++k) bit_set(pmm->used, start + k);
                pmm->stats.used_pages += count;
                pmm->stats.free_pages -= count;
                return start * PMM_PAGE_SIZE;
            }
        } else {
            run = 0;
        }
    }
    return PMM_NULL;
}

enum pmm_result pmm_free_page(struct pmm *pmm, uint64_t phys)
{
    if (!pmm->initialized) return PMM_ERR_RANGE;
    if (phys == 0) return PMM_ERR_NULL;
    if (phys % PMM_PAGE_SIZE != 0) return PMM_ERR_ALIGN;
    uint64_t f = phys / PMM_PAGE_SIZE;
    if (f >= pmm->frame_count) return PMM_ERR_RANGE;
    if (bit_test(pmm->reserved, f)) return PMM_ERR_RESERVED;
    if (!bit_test(pmm->used, f)) return PMM_ERR_DOUBLE_FREE;

    bit_clear(pmm->used, f);
    pmm->stats.used_pages--;
    pmm->stats.free_pages++;
    if (f < pmm->next_hint) pmm->next_hint = f; /* bias reuse toward low frames */
    return PMM_OK;
}

enum pmm_result pmm_free_pages(struct pmm *pmm, uint64_t phys, uint64_t count)
{
    if (count == 0) return PMM_OK;
    if (!pmm->initialized) return PMM_ERR_RANGE;
    if (phys == 0) return PMM_ERR_NULL;
    if (phys % PMM_PAGE_SIZE != 0) return PMM_ERR_ALIGN;

    uint64_t f0 = phys / PMM_PAGE_SIZE;
    if (f0 >= pmm->frame_count || count > pmm->frame_count - f0) return PMM_ERR_RANGE;

    /* Validate every frame before releasing any, so an error frees nothing. */
    for (uint64_t k = 0; k < count; ++k) {
        uint64_t f = f0 + k;
        if (bit_test(pmm->reserved, f)) return PMM_ERR_RESERVED;
        if (!bit_test(pmm->used, f)) return PMM_ERR_DOUBLE_FREE;
    }
    for (uint64_t k = 0; k < count; ++k) bit_clear(pmm->used, f0 + k);
    pmm->stats.used_pages -= count;
    pmm->stats.free_pages += count;
    if (f0 < pmm->next_hint) pmm->next_hint = f0;
    return PMM_OK;
}

struct pmm_stats pmm_get_stats(const struct pmm *pmm)
{
    return pmm->stats;
}

const char *pmm_strerror(enum pmm_result r)
{
    switch (r) {
    case PMM_OK:            return "ok";
    case PMM_ERR_NULL:      return "null address";
    case PMM_ERR_ALIGN:     return "misaligned address";
    case PMM_ERR_RANGE:     return "address out of range";
    case PMM_ERR_DOUBLE_FREE:return "double free";
    case PMM_ERR_RESERVED:  return "reserved frame";
    case PMM_ERR_NOMEM:     return "no region large enough for bitmap";
    case PMM_ERR_EMPTY:     return "no usable memory";
    }
    return "unknown";
}
