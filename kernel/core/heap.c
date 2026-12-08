/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "heap.h"
#include "pmm.h"
#include <stdint.h>
#include <stddef.h>

#if !defined(HEAP_HOST_TEST)
#include "serial.h"
#endif

#define HEAP_MAGIC     0x50414548u /* "HEAP" */
#define HEAP_SMALL     1u
#define HEAP_LARGE     2u
#define HEAP_HDR_BYTES 16u
#define HEAP_MAX_SMALL 2048u

static const uint16_t class_sizes[HEAP_NUM_CLASSES] = {
    16, 32, 64, 128, 256, 512, 1024, 2048
};

/* 16-byte header at the base of every frame the heap owns. */
struct slab_header {
    uint32_t magic;
    uint16_t class_index; /* small: class; large: 0xFFFF */
    uint16_t kind;        /* HEAP_SMALL / HEAP_LARGE */
    uint64_t pages;       /* frames backing this header (small: 1) */
};

static inline void *phys_to_ptr(const struct heap *h, uint64_t phys)
{
    return (void *)(uintptr_t)(phys + h->hhdm);
}
static inline uint64_t ptr_to_phys(const struct heap *h, const void *p)
{
    return (uint64_t)(uintptr_t)p - h->hhdm;
}
static inline void *page_base(const void *p)
{
    return (void *)((uintptr_t)p & ~(uintptr_t)(PMM_PAGE_SIZE - 1));
}

static void heap_memzero(void *p, uint64_t n)
{
    uint8_t *b = p;
    for (uint64_t i = 0; i < n; ++i) b[i] = 0;
}
static void heap_memcpy(void *dst, const void *src, uint64_t n)
{
    uint8_t *d = dst;
    const uint8_t *s = src;
    for (uint64_t i = 0; i < n; ++i) d[i] = s[i];
}

static int size_class(uint64_t size)
{
    for (int i = 0; i < HEAP_NUM_CLASSES; ++i)
        if (size <= class_sizes[i]) return i;
    return -1;
}

void heap_create(struct heap *h, struct pmm *pmm, uint64_t hhdm)
{
    h->pmm = pmm;
    h->hhdm = hhdm;
    for (int i = 0; i < HEAP_NUM_CLASSES; ++i) h->freelist[i] = NULL;
    heap_memzero(&h->stats, sizeof h->stats);
    h->initialized = 1;
}

/* Allocate one frame, carve it into free objects of the given class. */
static int heap_refill(struct heap *h, int ci)
{
    uint64_t phys = pmm_alloc_page(h->pmm);
    if (phys == PMM_NULL) return 0;

    void *base = phys_to_ptr(h, phys);
    struct slab_header *hdr = base;
    hdr->magic = HEAP_MAGIC;
    hdr->class_index = (uint16_t)ci;
    hdr->kind = HEAP_SMALL;
    hdr->pages = 1;

    uint16_t cs = class_sizes[ci];
    uint64_t count = (PMM_PAGE_SIZE - HEAP_HDR_BYTES) / cs;
    uint8_t *obj = (uint8_t *)base + HEAP_HDR_BYTES;
    for (uint64_t k = 0; k < count; ++k) {
        void *o = obj + k * cs;
        *(void **)o = h->freelist[ci];
        h->freelist[ci] = o;
    }
    h->stats.slab_pages++;
    return 1;
}

void *heap_alloc(struct heap *h, uint64_t size)
{
    if (!h->initialized || size == 0) return NULL;

    if (size <= HEAP_MAX_SMALL) {
        int ci = size_class(size);
        if (h->freelist[ci] == NULL && !heap_refill(h, ci)) return NULL;
        void *o = h->freelist[ci];
        h->freelist[ci] = *(void **)o;
        h->stats.live++;
        h->stats.total_alloc++;
        h->stats.bytes_live += class_sizes[ci];
        return o;
    }

    uint64_t pages = (size + HEAP_HDR_BYTES + PMM_PAGE_SIZE - 1) / PMM_PAGE_SIZE;
    uint64_t phys = pmm_alloc_pages(h->pmm, pages);
    if (phys == PMM_NULL) return NULL;

    struct slab_header *hdr = phys_to_ptr(h, phys);
    hdr->magic = HEAP_MAGIC;
    hdr->class_index = 0xFFFF;
    hdr->kind = HEAP_LARGE;
    hdr->pages = pages;
    h->stats.live++;
    h->stats.total_alloc++;
    h->stats.large_pages += pages;
    h->stats.bytes_live += pages * PMM_PAGE_SIZE - HEAP_HDR_BYTES;
    return (uint8_t *)hdr + HEAP_HDR_BYTES;
}

void *heap_zalloc(struct heap *h, uint64_t size)
{
    void *p = heap_alloc(h, size);
    if (p) heap_memzero(p, size);
    return p;
}

void heap_free(struct heap *h, void *ptr)
{
    if (!h->initialized || ptr == NULL) return;

    struct slab_header *hdr = page_base(ptr);
    if (hdr->magic != HEAP_MAGIC) { h->stats.invalid_frees++; return; }

    if (hdr->kind == HEAP_SMALL) {
        uint16_t ci = hdr->class_index;
        if (ci >= HEAP_NUM_CLASSES) { h->stats.invalid_frees++; return; }
        /* Reject a double free rather than corrupt the free list. */
        for (void *p = h->freelist[ci]; p; p = *(void **)p)
            if (p == ptr) { h->stats.double_frees++; return; }
        *(void **)ptr = h->freelist[ci];
        h->freelist[ci] = ptr;
        h->stats.live--;
        h->stats.total_free++;
        h->stats.bytes_live -= class_sizes[ci];
    } else if (hdr->kind == HEAP_LARGE) {
        uint64_t pages = hdr->pages;
        enum pmm_result r = pmm_free_pages(h->pmm, ptr_to_phys(h, hdr), pages);
        if (r != PMM_OK) { h->stats.double_frees++; return; }
        hdr->magic = 0;
        h->stats.large_pages -= pages;
        h->stats.live--;
        h->stats.total_free++;
        h->stats.bytes_live -= pages * PMM_PAGE_SIZE - HEAP_HDR_BYTES;
    } else {
        h->stats.invalid_frees++;
    }
}

void *heap_realloc(struct heap *h, void *ptr, uint64_t size)
{
    if (ptr == NULL) return heap_alloc(h, size);
    if (size == 0) { heap_free(h, ptr); return NULL; }

    struct slab_header *hdr = page_base(ptr);
    if (hdr->magic != HEAP_MAGIC) { h->stats.invalid_frees++; return NULL; }

    uint64_t old_usable = (hdr->kind == HEAP_SMALL)
        ? class_sizes[hdr->class_index]
        : hdr->pages * PMM_PAGE_SIZE - HEAP_HDR_BYTES;

    void *n = heap_alloc(h, size);
    if (!n) return NULL; /* original left intact on failure */
    heap_memcpy(n, ptr, size < old_usable ? size : old_usable);
    heap_free(h, ptr);
    return n;
}

struct heap_stats heap_get_stats(const struct heap *h)
{
    return h->stats;
}

/* ---- Kernel-global heap ---- */

static struct heap kernel_heap;

void *kmalloc(uint64_t size)             { return heap_alloc(&kernel_heap, size); }
void *kzalloc(uint64_t size)             { return heap_zalloc(&kernel_heap, size); }
void *krealloc(void *ptr, uint64_t size) { return heap_realloc(&kernel_heap, ptr, size); }
void  kfree(void *ptr)                   { heap_free(&kernel_heap, ptr); }

#if !defined(HEAP_HOST_TEST)
/* Boot self-test on live firmware memory: exercise small alloc/write/reuse,
 * verify a large allocation returns its frames exactly, and confirm a double
 * free is caught. */
static void heap_selftest(void)
{
    int ok = 1;

    void *a = heap_alloc(&kernel_heap, 24);
    void *c = heap_alloc(&kernel_heap, 24);
    ok &= (a != NULL) && (c != NULL) && (a != c);
    if (a) {
        uint8_t *p = a;
        for (int i = 0; i < 24; ++i) p[i] = (uint8_t)(i + 1);
        for (int i = 0; i < 24; ++i) if (p[i] != (uint8_t)(i + 1)) ok = 0;
    }
    heap_free(&kernel_heap, a);
    void *a2 = heap_alloc(&kernel_heap, 24);
    ok &= (a2 == a); /* freed object reused */

    struct pmm_stats pb = pmm_get_stats(kernel_heap.pmm);
    void *big = heap_alloc(&kernel_heap, 9000);
    ok &= (big != NULL);
    heap_free(&kernel_heap, big);
    ok &= (pmm_get_stats(kernel_heap.pmm).free_pages == pb.free_pages);

    struct heap_stats s1 = heap_get_stats(&kernel_heap);
    heap_free(&kernel_heap, a2);
    heap_free(&kernel_heap, a2); /* must be rejected */
    ok &= (heap_get_stats(&kernel_heap).double_frees == s1.double_frees + 1);
    heap_free(&kernel_heap, c);

    serial_write(ok ? "[HEAP][SELFTEST] PASS: alloc/reuse/large/double-free\r\n"
                    : "[HEAP][SELFTEST] FAIL\r\n");
}

void heap_init(struct pmm *pmm, uint64_t hhdm)
{
    heap_create(&kernel_heap, pmm, hhdm);
    serial_write("[HEAP] Kernel slab heap online (classes 16..2048, HHDM-backed)\r\n");
    heap_selftest();
}
#endif /* HEAP_HOST_TEST */
