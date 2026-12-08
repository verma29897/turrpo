/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "heap.h"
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

struct sim {
    uint8_t *ram;
    uint64_t hhdm;
    struct pmm pmm;
    struct heap heap;
};

static void sim_init(struct sim *s)
{
    const uint64_t MiB = 1024 * 1024;
    uint64_t size = 16 * MiB;
    s->ram = aligned_alloc(4096, size); /* page-aligned: heap needs it */
    if (!s->ram) { perror("aligned_alloc"); exit(2); }
    for (uint64_t i = 0; i < size; ++i) s->ram[i] = 0;
    s->hhdm = (uint64_t)(uintptr_t)s->ram;
    struct pmm_region regions[] = { { 0x100000, 15 * MiB, 1 } };
    if (pmm_init(&s->pmm, regions, 1, s->hhdm) != PMM_OK) { printf("pmm fail\n"); exit(2); }
    heap_create(&s->heap, &s->pmm, s->hhdm);
}

static void sim_free(struct sim *s) { free(s->ram); s->ram = NULL; }

static uint64_t pfree(struct sim *s) { return pmm_get_stats(&s->pmm).free_pages; }
static struct heap_stats hs(struct sim *s) { return heap_get_stats(&s->heap); }

static int aligned16(const void *p) { return ((uintptr_t)p & 15u) == 0; }

static void test_small_basic(void)
{
    printf("[test] small alloc: alignment, distinctness, write/read\n");
    struct sim s; sim_init(&s);

    void *a = heap_alloc(&s.heap, 10);
    void *b = heap_alloc(&s.heap, 10);
    CHECK(a && b && a != b, "two allocations are distinct");
    CHECK(aligned16(a) && aligned16(b), "allocations are 16-byte aligned");

    /* Write the full class width of each and confirm no overlap/corruption. */
    uint8_t *pa = a, *pb = b;
    for (int i = 0; i < 16; ++i) { pa[i] = 0xAA; pb[i] = 0x55; }
    int ok = 1;
    for (int i = 0; i < 16; ++i) if (pa[i] != 0xAA || pb[i] != 0x55) ok = 0;
    CHECK(ok, "adjacent objects do not corrupt each other");

    CHECK(hs(&s).live == 2, "live count tracks allocations");
    heap_free(&s.heap, a);
    heap_free(&s.heap, b);
    CHECK(hs(&s).live == 0, "live count returns to zero");
    sim_free(&s);
}

static void test_reuse_and_refill(void)
{
    printf("[test] free-list reuse and slab refill boundary\n");
    struct sim s; sim_init(&s);
    uint64_t f0 = pfree(&s);

    /* Class 16: first alloc refills a slab (one frame); freeing returns the
     * object to the free list (frame retained); re-alloc reuses it. */
    void *a = heap_alloc(&s.heap, 8);
    CHECK(pfree(&s) == f0 - 1, "first small alloc consumes one frame");
    CHECK(hs(&s).slab_pages == 1, "one slab page");
    heap_free(&s.heap, a);
    CHECK(pfree(&s) == f0 - 1, "freeing a small object retains the slab frame");
    void *a2 = heap_alloc(&s.heap, 8);
    CHECK(a2 == a, "freed object is reused");
    CHECK(pfree(&s) == f0 - 1, "reuse consumes no new frame");

    /* Class 2048 yields exactly one object per slab, so the 2nd allocation of
     * that class forces a second slab frame -- a clean refill-boundary test. */
    void *x = heap_alloc(&s.heap, 2000);
    uint64_t after_x = pfree(&s);
    void *y = heap_alloc(&s.heap, 2000);
    CHECK(x && y && x != y, "two 2048-class objects");
    CHECK(pfree(&s) == after_x - 1, "second 2048-class alloc adds one slab frame");

    heap_free(&s.heap, a2);
    heap_free(&s.heap, x);
    heap_free(&s.heap, y);
    sim_free(&s);
}

static void test_large_roundtrip(void)
{
    printf("[test] large allocation returns its frames exactly\n");
    struct sim s; sim_init(&s);
    uint64_t f0 = pfree(&s);

    void *big = heap_alloc(&s.heap, 9000); /* ceil((9000+16)/4096) = 3 frames */
    CHECK(big != NULL, "large alloc succeeds");
    CHECK(aligned16(big), "large alloc 16-byte aligned");
    CHECK(pfree(&s) == f0 - 3, "large alloc consumes 3 frames");
    CHECK(hs(&s).large_pages == 3, "large_pages tracked");

    /* Writable across the whole request. */
    uint8_t *p = big; for (int i = 0; i < 9000; ++i) p[i] = (uint8_t)i;
    int ok = 1; for (int i = 0; i < 9000; ++i) if (p[i] != (uint8_t)i) ok = 0;
    CHECK(ok, "large region fully writable");

    heap_free(&s.heap, big);
    CHECK(pfree(&s) == f0, "large free returns every frame (no leak)");
    CHECK(hs(&s).large_pages == 0, "large_pages cleared");
    sim_free(&s);
}

static void test_zalloc_realloc(void)
{
    printf("[test] zalloc zeroes; realloc preserves contents\n");
    struct sim s; sim_init(&s);

    uint8_t *z = heap_zalloc(&s.heap, 100);
    int zero = 1; for (int i = 0; i < 100; ++i) if (z[i]) zero = 0;
    CHECK(z && zero, "zalloc returns zeroed memory");

    uint8_t *r = heap_alloc(&s.heap, 40);
    for (int i = 0; i < 40; ++i) r[i] = (uint8_t)(i + 1);
    uint8_t *r2 = heap_realloc(&s.heap, r, 300); /* grow: small -> larger small */
    int keep = 1; for (int i = 0; i < 40; ++i) if (r2[i] != (uint8_t)(i + 1)) keep = 0;
    CHECK(r2 && keep, "realloc preserves original bytes");

    CHECK(heap_realloc(&s.heap, r2, 0) == NULL, "realloc to 0 frees and returns NULL");
    heap_free(&s.heap, z);
    sim_free(&s);
}

static void test_error_paths(void)
{
    printf("[test] double free and invalid pointer are rejected\n");
    struct sim s; sim_init(&s);

    void *a = heap_alloc(&s.heap, 50);
    struct heap_stats s0 = hs(&s);
    heap_free(&s.heap, a);
    heap_free(&s.heap, a); /* double free */
    CHECK(hs(&s).double_frees == s0.double_frees + 1, "double free detected");

    /* Free list stays usable after a rejected double free. */
    void *b = heap_alloc(&s.heap, 50);
    CHECK(b == a, "allocator still serves from the free list");

    /* A pointer into a page with no heap magic is rejected, not dereferenced
     * as a header blindly. */
    uint8_t *foreign = aligned_alloc(4096, 4096);
    for (int i = 0; i < 4096; ++i) foreign[i] = 0;
    struct heap_stats s1 = hs(&s);
    heap_free(&s.heap, foreign + 64);
    CHECK(hs(&s).invalid_frees == s1.invalid_frees + 1, "non-heap pointer rejected");
    free(foreign);

    heap_free(&s.heap, b);
    CHECK(hs(&s).live == 0, "no live allocations remain");
    sim_free(&s);
}

static void test_exhaustion(void)
{
    printf("[test] allocator returns NULL under memory pressure\n");
    struct sim s; sim_init(&s);
    uint64_t got = 0;
    for (;;) {
        void *p = heap_alloc(&s.heap, 4096); /* large, 2 frames each */
        if (!p) break;
        if (++got > 100000) { CHECK(0, "unbounded allocation"); break; }
    }
    CHECK(got > 0, "made progress before exhaustion");
    CHECK(heap_alloc(&s.heap, 4096) == NULL, "stays NULL once exhausted");
    sim_free(&s);
}

int main(void)
{
    test_small_basic();
    test_reuse_and_refill();
    test_large_roundtrip();
    test_zalloc_realloc();
    test_error_paths();
    test_exhaustion();

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    if (g_failures) { printf("RESULT: FAIL\n"); return 1; }
    printf("RESULT: PASS\n");
    return 0;
}
