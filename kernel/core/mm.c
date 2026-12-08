/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "mm.h"
#include "pmm.h"
#include "heap.h"
#include "limine.h"
#include "serial.h"
#include "arch.h"
#include <stdint.h>

/* Virtual memory bring-up is architecture-specific and currently implemented
 * only for x86_64. The call is feature-gated so the aarch64 build, which has no
 * vmm.c yet, still links. This gate is conditional wiring, not a register/MMIO
 * assumption in shared code. */
#if defined(__x86_64__)
#include "vmm.h"
#endif

/* Upper bound on memory-map entries we copy. Real firmware maps hold a few
 * dozen entries; this cap keeps the staging array bounded and statically
 * sized. If a map ever exceeds it, we halt rather than truncate silently. */
#define MM_MAX_REGIONS 256

static struct pmm kernel_pmm;
static struct pmm_region regions[MM_MAX_REGIONS];
static uint64_t kernel_hhdm;

struct pmm *mm_pmm(void) { return &kernel_pmm; }
uint64_t mm_hhdm(void) { return kernel_hhdm; }

static void put_dec(uint64_t v)
{
    char buf[21];
    unsigned i = 20;
    buf[20] = '\0';
    if (v == 0) { serial_write("0"); return; }
    while (v) { buf[--i] = (char)('0' + (v % 10)); v /= 10; }
    serial_write(&buf[i]);
}

static void put_hex(uint64_t v)
{
    static const char d[] = "0123456789abcdef";
    char buf[19] = "0x0000000000000000";
    for (unsigned i = 0; i < 16; ++i)
        buf[2 + i] = d[(v >> ((15u - i) * 4u)) & 0xfu];
    serial_write(buf);
}

__attribute__((noreturn))
static void mm_fatal(const char *why)
{
    serial_write("[MM][FATAL] ");
    serial_write(why);
    serial_write("\r\n");
    arch_halt_forever();
}

/* Runtime invariant check on live firmware memory: allocate two distinct
 * frames, free them, confirm a double-free is rejected, and confirm the
 * accounting returns to its starting point. */
static void mm_selftest(void)
{
    struct pmm_stats before = pmm_get_stats(&kernel_pmm);
    uint64_t a = pmm_alloc_page(&kernel_pmm);
    uint64_t b = pmm_alloc_page(&kernel_pmm);
    if (a == PMM_NULL || b == PMM_NULL || a == b ||
        (a % PMM_PAGE_SIZE) != 0 || (b % PMM_PAGE_SIZE) != 0) {
        serial_write("[MM][SELFTEST] FAIL: allocation\r\n");
        return;
    }
    enum pmm_result r1 = pmm_free_page(&kernel_pmm, a);
    enum pmm_result r2 = pmm_free_page(&kernel_pmm, b);
    enum pmm_result r3 = pmm_free_page(&kernel_pmm, a); /* must be rejected */
    struct pmm_stats after = pmm_get_stats(&kernel_pmm);
    if (r1 == PMM_OK && r2 == PMM_OK && r3 == PMM_ERR_DOUBLE_FREE &&
        after.free_pages == before.free_pages &&
        after.used_pages == before.used_pages) {
        serial_write("[MM][SELFTEST] PASS: alloc/free/double-free invariants\r\n");
    } else {
        serial_write("[MM][SELFTEST] FAIL: invariants\r\n");
    }
}

void mm_init(void)
{
    serial_write("[MM] Initializing physical memory manager\r\n");

    if (!limine_base_revision_supported())
        mm_fatal("Limine base revision not supported by bootloader");

    struct limine_memmap_response *map = limine_memmap();
    if (!map || map->entry_count == 0)
        mm_fatal("no Limine memory map response");

    uint64_t hhdm = 0;
    if (!limine_hhdm(&hhdm))
        mm_fatal("no Limine HHDM response");
    kernel_hhdm = hhdm;

    uint64_t n = map->entry_count;
    if (n > MM_MAX_REGIONS)
        mm_fatal("memory map has too many entries");

    serial_write("[MM] HHDM offset=");
    put_hex(hhdm);
    serial_write(" entries=");
    put_dec(n);
    serial_write("\r\n");

    uint64_t usable_bytes = 0;
    uint64_t usable_top = 0; /* highest end of any usable region, for the HHDM map */
    for (uint64_t i = 0; i < n; ++i) {
        struct limine_memmap_entry *e = map->entries[i];
        regions[i].base = e->base;
        regions[i].length = e->length;
        regions[i].usable = (e->type == LIMINE_MEMMAP_USABLE);
        if (regions[i].usable) {
            usable_bytes += e->length;
            if (e->base + e->length > usable_top)
                usable_top = e->base + e->length;
        }
    }

    enum pmm_result r = pmm_init(&kernel_pmm, regions, n, hhdm);
    if (r != PMM_OK)
        mm_fatal(pmm_strerror(r));

    struct pmm_stats s = pmm_get_stats(&kernel_pmm);
    serial_write("[MM] Highest address=");
    put_hex(s.highest_addr);
    serial_write("\r\n[MM] Frames total=");
    put_dec(s.total_pages);
    serial_write(" free=");
    put_dec(s.free_pages);
    serial_write(" used=");
    put_dec(s.used_pages);
    serial_write(" reserved=");
    put_dec(s.reserved_pages);
    serial_write("\r\n[MM] Usable RAM=");
    put_dec(usable_bytes >> 20);
    serial_write(" MiB, bitmap at phys=");
    put_hex(s.bitmap_phys);
    serial_write(" (");
    put_dec(s.bitmap_bytes * 2);
    serial_write(" bytes)\r\n");

    mm_selftest();
    serial_write("[MM] Physical memory manager ready\r\n");

    heap_init(&kernel_pmm, hhdm);

#if defined(__x86_64__)
    vmm_init(&kernel_pmm, hhdm);
    /* Switch off the bootloader's page tables onto our own, now that the HHDM
     * extent and a working allocator are known. The heap stays valid: it is
     * HHDM-backed and the new tables reproduce the HHDM. */
    vmm_paging_activate(&kernel_pmm, hhdm, usable_top);
#endif
}
