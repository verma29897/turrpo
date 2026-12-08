/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "pmm.h"

#include <stdio.h>
#include <stdlib.h>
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

/* A simulated machine: a RAM buffer plus a pmm that addresses it. */
struct sim {
    uint8_t *ram;
    uint64_t ram_size;
    struct pmm pmm;
};

static enum pmm_result sim_init(struct sim *s, uint64_t ram_size,
                                const struct pmm_region *regions, uint64_t n)
{
    s->ram_size = ram_size;
    s->ram = calloc(1, ram_size ? ram_size : 1);
    if (!s->ram) { perror("calloc"); exit(2); }
    uint64_t hhdm = (uint64_t)(uintptr_t)s->ram;
    return pmm_init(&s->pmm, regions, n, hhdm);
}

static void sim_free(struct sim *s) { free(s->ram); s->ram = NULL; }

static int invariant_holds(const struct pmm *p)
{
    struct pmm_stats st = pmm_get_stats(p);
    return st.free_pages + st.used_pages + st.reserved_pages == st.total_pages;
}

/* ---- Scenario A: a typical 16 MiB map, full allocator exercise ---- */
static void test_basic(void)
{
    printf("[test] basic alloc/free over 16 MiB\n");
    const uint64_t MiB = 1024 * 1024;
    struct pmm_region regions[] = {
        { 0x0,       0x1000,        0 },          /* frame 0 area: reserved */
        { 0x100000,  15 * MiB + 0, 1 },           /* 1 MiB .. 16 MiB: usable */
    };
    struct sim s;
    enum pmm_result r = sim_init(&s, 16 * MiB, regions, 2);
    CHECK(r == PMM_OK, "init should succeed");

    struct pmm_stats st = pmm_get_stats(&s.pmm);
    CHECK(st.total_pages == (16 * MiB) / PMM_PAGE_SIZE, "total frames == 4096");
    CHECK(st.used_pages == 0, "nothing allocated right after init");
    CHECK(st.bitmap_phys == 0x100000, "bitmap lives in the usable region base");
    CHECK(invariant_holds(&s.pmm), "free+used+reserved == total after init");

    /* A single allocation is non-null, aligned, in range, not the bitmap. */
    uint64_t p = pmm_alloc_page(&s.pmm);
    CHECK(p != PMM_NULL, "alloc returns a frame");
    CHECK(p % PMM_PAGE_SIZE == 0, "allocation is page-aligned");
    CHECK(p >= 0x100000 && p < 16 * MiB, "allocation inside usable RAM");
    CHECK(p != st.bitmap_phys, "allocation is not the bitmap frame");
    struct pmm_stats st2 = pmm_get_stats(&s.pmm);
    CHECK(st2.used_pages == 1 && st2.free_pages == st.free_pages - 1,
          "accounting updates on alloc");

    /* Free restores the accounting exactly. */
    CHECK(pmm_free_page(&s.pmm, p) == PMM_OK, "free succeeds");
    CHECK(pmm_get_stats(&s.pmm).free_pages == st.free_pages, "free restores count");

    /* Error paths. */
    uint64_t q = pmm_alloc_page(&s.pmm);
    CHECK(pmm_free_page(&s.pmm, q) == PMM_OK, "free q");
    CHECK(pmm_free_page(&s.pmm, q) == PMM_ERR_DOUBLE_FREE, "double free detected");
    CHECK(pmm_free_page(&s.pmm, 0) == PMM_ERR_NULL, "free(0) rejected");
    CHECK(pmm_free_page(&s.pmm, 0x100001) == PMM_ERR_ALIGN, "misaligned rejected");
    CHECK(pmm_free_page(&s.pmm, 64 * MiB) == PMM_ERR_RANGE, "out-of-range rejected");
    CHECK(pmm_free_page(&s.pmm, st.bitmap_phys) == PMM_ERR_RESERVED,
          "freeing the bitmap frame rejected");
    CHECK(invariant_holds(&s.pmm), "invariant holds after error paths");

    sim_free(&s);
}

/* ---- Scenario B: exhaustion and recovery ---- */
static void test_exhaustion(void)
{
    printf("[test] exhaustion and recovery\n");
    const uint64_t MiB = 1024 * 1024;
    struct pmm_region regions[] = {
        { 0x100000, 7 * MiB, 1 }, /* 1 MiB .. 8 MiB usable */
    };
    struct sim s;
    CHECK(sim_init(&s, 8 * MiB, regions, 1) == PMM_OK, "init");
    uint64_t free0 = pmm_get_stats(&s.pmm).free_pages;
    CHECK(free0 > 0, "some free pages");

    uint64_t got = 0, last = PMM_NULL;
    for (;;) {
        uint64_t a = pmm_alloc_page(&s.pmm);
        if (a == PMM_NULL) break;
        got++;
        last = a;
    }
    CHECK(got == free0, "allocated exactly the free-page count");
    CHECK(pmm_get_stats(&s.pmm).free_pages == 0, "pool is empty");
    CHECK(pmm_alloc_page(&s.pmm) == PMM_NULL, "further alloc fails");

    /* Free one and reallocate it. */
    CHECK(pmm_free_page(&s.pmm, last) == PMM_OK, "free one back");
    uint64_t again = pmm_alloc_page(&s.pmm);
    CHECK(again != PMM_NULL, "alloc after free succeeds");
    CHECK(invariant_holds(&s.pmm), "invariant after exhaustion cycle");
    sim_free(&s);
}

/* ---- Scenario C: contiguous allocation ---- */
static void test_contiguous(void)
{
    printf("[test] contiguous multi-page allocation\n");
    const uint64_t MiB = 1024 * 1024;
    struct pmm_region regions[] = {
        { 0x100000, 15 * MiB, 1 },
    };
    struct sim s;
    CHECK(sim_init(&s, 16 * MiB, regions, 1) == PMM_OK, "init");

    uint64_t base = pmm_alloc_pages(&s.pmm, 10);
    CHECK(base != PMM_NULL, "10 contiguous frames allocated");
    CHECK(base % PMM_PAGE_SIZE == 0, "contiguous base aligned");
    /* The 10 frames must all be busy: freeing them all must succeed once. */
    CHECK(pmm_free_pages(&s.pmm, base, 10) == PMM_OK, "free the run");
    CHECK(pmm_free_pages(&s.pmm, base, 10) == PMM_ERR_DOUBLE_FREE,
          "second free of the run rejected");

    /* A run larger than the whole pool cannot be satisfied. */
    uint64_t total = pmm_get_stats(&s.pmm).total_pages;
    CHECK(pmm_alloc_pages(&s.pmm, total + 1) == PMM_NULL, "oversized run fails");
    CHECK(invariant_holds(&s.pmm), "invariant after contiguous tests");
    sim_free(&s);
}

/* ---- Scenario D: partial-frame regions at unaligned boundaries ---- */
static void test_partial_frames(void)
{
    printf("[test] unaligned region: only fully-contained frames are free\n");
    /* Usable region [0x100800, 0x140800): base and end both mid-frame.
     * Fully-contained frames are 0x101..0x13F inclusive = 63 frames. The
     * straddling frames 0x100 and 0x140 must stay reserved. The tiny bitmap
     * (82 bytes) sits at 0x100800, inside frame 0x100, which is already an
     * excluded edge frame, so it does not reduce the 63. */
    struct pmm_region regions[] = {
        { 0x100800, 0x40000, 1 },
    };
    struct sim s;
    CHECK(sim_init(&s, 0x141000, regions, 1) == PMM_OK, "init");
    struct pmm_stats st = pmm_get_stats(&s.pmm);
    CHECK(st.free_pages == 63, "exactly 63 fully-contained frames are free");
    /* Frame 0x140 straddles the end; its address must never be allocatable. */
    CHECK(pmm_free_page(&s.pmm, 0x140000) == PMM_ERR_RESERVED,
          "straddling end frame is reserved");
    CHECK(invariant_holds(&s.pmm), "invariant with unaligned region");
    sim_free(&s);
}

/* ---- Scenario E: degenerate maps ---- */
static void test_degenerate(void)
{
    printf("[test] empty and too-small maps\n");
    struct pmm pmm;

    /* No usable memory at all. */
    struct pmm_region none[] = {
        { 0x0, 0x100000, 0 },
    };
    CHECK(pmm_init(&pmm, none, 1, 0) == PMM_ERR_EMPTY, "all-reserved -> EMPTY");
    CHECK(pmm_init(&pmm, none, 0, 0) == PMM_ERR_EMPTY, "zero regions -> EMPTY");

    /* A huge reserved span forces a large bitmap; the only usable region is a
     * single page, too small to host it. No memory is dereferenced. */
    struct pmm_region tiny[] = {
        { 0x0,        0x100000000ULL, 0 }, /* 4 GiB reserved -> big bitmap */
        { 0x1000,     0x1000,         1 }, /* one usable page */
    };
    CHECK(pmm_init(&pmm, tiny, 2, 0) == PMM_ERR_NOMEM,
          "no region large enough -> NOMEM");
}

int main(void)
{
    test_basic();
    test_exhaustion();
    test_contiguous();
    test_partial_frames();
    test_degenerate();

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    if (g_failures) {
        printf("RESULT: FAIL\n");
        return 1;
    }
    printf("RESULT: PASS\n");
    return 0;
}
