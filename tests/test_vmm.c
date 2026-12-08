/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "vmm.h"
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
};

static void sim_init(struct sim *s)
{
    const uint64_t MiB = 1024 * 1024;
    s->ram = calloc(1, 16 * MiB);
    if (!s->ram) { perror("calloc"); exit(2); }
    s->hhdm = (uint64_t)(uintptr_t)s->ram;
    struct pmm_region regions[] = {
        { 0x100000, 15 * MiB, 1 },
    };
    if (pmm_init(&s->pmm, regions, 1, s->hhdm) != PMM_OK) {
        printf("pmm_init failed\n");
        exit(2);
    }
}

static void sim_free(struct sim *s) { free(s->ram); s->ram = NULL; }

static uint64_t freec(struct sim *s) { return pmm_get_stats(&s->pmm).free_pages; }

static void test_map_translate(void)
{
    printf("[test] map / translate / permissions / errors\n");
    struct sim s; sim_init(&s);
    uint64_t f0 = freec(&s);

    struct addr_space as;
    CHECK(vmm_create(&as, &s.pmm, s.hhdm) == VMM_OK, "create");
    CHECK(freec(&s) == f0 - 1, "create consumes one frame (root)");

    uint64_t va = 0x400000, pa = 0x222000, out = 0;
    CHECK(vmm_map(&as, va, pa, VMM_WRITE, &s.pmm, s.hhdm) == VMM_OK, "map");
    CHECK(freec(&s) == f0 - 4, "first map builds pdpt+pd+pt (3 frames)");
    CHECK(vmm_translate(&as, va, &out, s.hhdm) && out == pa, "translate base");
    CHECK(vmm_translate(&as, va | 0x123, &out, s.hhdm) && out == (pa | 0x123),
          "translate carries in-page offset");

    /* A second page in the same PT reuses the existing tables. */
    CHECK(vmm_map(&as, va + 0x1000, pa + 0x1000, VMM_WRITE, &s.pmm, s.hhdm) == VMM_OK,
          "map adjacent page");
    CHECK(freec(&s) == f0 - 4, "adjacent map allocates no new tables");

    /* Error paths. */
    CHECK(vmm_map(&as, va, pa, VMM_WRITE, &s.pmm, s.hhdm) == VMM_ERR_EXISTS,
          "double map rejected");
    CHECK(vmm_map(&as, va + 1, pa, VMM_WRITE, &s.pmm, s.hhdm) == VMM_ERR_ALIGN,
          "unaligned va rejected");
    CHECK(vmm_map(&as, va + 0x2000, pa + 1, VMM_WRITE, &s.pmm, s.hhdm) == VMM_ERR_ALIGN,
          "unaligned pa rejected");
    CHECK(vmm_translate(&as, 0x800000, &out, s.hhdm) == 0, "unmapped translate = 0");

    vmm_destroy(&as, &s.pmm, s.hhdm);
    CHECK(freec(&s) == f0, "destroy returns every frame");
    sim_free(&s);
}

static void test_unmap_reclaim(void)
{
    printf("[test] unmap reclaims empty page tables\n");
    struct sim s; sim_init(&s);
    uint64_t f0 = freec(&s);
    uint64_t out = 0;

    struct addr_space as;
    vmm_create(&as, &s.pmm, s.hhdm);
    uint64_t va = 0x400000, pa = 0x600000;
    vmm_map(&as, va, pa, VMM_WRITE, &s.pmm, s.hhdm);
    vmm_map(&as, va + 0x1000, pa + 0x1000, VMM_WRITE, &s.pmm, s.hhdm);
    CHECK(freec(&s) == f0 - 4, "root + pdpt + pd + pt");

    /* Removing one of two pages must NOT reclaim the still-used PT. */
    CHECK(vmm_unmap(&as, va + 0x1000, &s.pmm, s.hhdm) == VMM_OK, "unmap one");
    CHECK(freec(&s) == f0 - 4, "PT kept while still in use");
    CHECK(vmm_translate(&as, va, &out, s.hhdm) && out == pa, "survivor still mapped");
    CHECK(vmm_translate(&as, va + 0x1000, &out, s.hhdm) == 0, "unmapped page gone");

    /* Removing the last page reclaims pt, pd and pdpt (root remains). */
    CHECK(vmm_unmap(&as, va, &s.pmm, s.hhdm) == VMM_OK, "unmap last");
    CHECK(freec(&s) == f0 - 1, "pt/pd/pdpt reclaimed, root remains");
    CHECK(vmm_translate(&as, va, &out, s.hhdm) == 0, "nothing mapped");

    /* Unmapping an absent page is an error, not a crash. */
    CHECK(vmm_unmap(&as, va, &s.pmm, s.hhdm) == VMM_ERR_NOTMAP, "unmap absent");

    vmm_destroy(&as, &s.pmm, s.hhdm);
    CHECK(freec(&s) == f0, "destroy returns root");
    sim_free(&s);
}

static void test_separate_subtrees(void)
{
    printf("[test] distinct PML4 entries get independent table chains\n");
    struct sim s; sim_init(&s);
    uint64_t f0 = freec(&s);

    struct addr_space as;
    vmm_create(&as, &s.pmm, s.hhdm);
    uint64_t lo = 0x0000000000400000ULL; /* PML4 entry 0 */
    uint64_t hi = 0xffffffff80000000ULL; /* PML4 entry 511 */
    CHECK(vmm_map(&as, lo, 0x100000, VMM_WRITE, &s.pmm, s.hhdm) == VMM_OK, "map lo");
    CHECK(vmm_map(&as, hi, 0x101000, VMM_WRITE | VMM_EXEC, &s.pmm, s.hhdm) == VMM_OK,
          "map hi");
    CHECK(freec(&s) == f0 - 7, "root + two full 3-level chains");

    uint64_t out = 0;
    CHECK(vmm_translate(&as, lo, &out, s.hhdm) && out == 0x100000, "lo translates");
    CHECK(vmm_translate(&as, hi, &out, s.hhdm) && out == 0x101000, "hi translates");

    vmm_destroy(&as, &s.pmm, s.hhdm);
    CHECK(freec(&s) == f0, "destroy frees both subtrees");
    sim_free(&s);
}

static void test_map_range(void)
{
    printf("[test] map_range maps and translates every page\n");
    struct sim s; sim_init(&s);
    uint64_t f0 = freec(&s);

    struct addr_space as;
    vmm_create(&as, &s.pmm, s.hhdm);
    uint64_t va = 0x800000, pa = 0x900000, n = 8;
    CHECK(vmm_map_range(&as, va, pa, n, VMM_WRITE, &s.pmm, s.hhdm) == VMM_OK,
          "map_range");
    int all = 1;
    for (uint64_t k = 0; k < n; ++k) {
        uint64_t out = 0;
        if (!vmm_translate(&as, va + k * PMM_PAGE_SIZE, &out, s.hhdm) ||
            out != pa + k * PMM_PAGE_SIZE)
            all = 0;
    }
    CHECK(all, "every page in range translates correctly");
    for (uint64_t k = 0; k < n; ++k)
        vmm_unmap(&as, va + k * PMM_PAGE_SIZE, &s.pmm, s.hhdm);
    CHECK(freec(&s) == f0 - 1, "range fully reclaimed to root");

    vmm_destroy(&as, &s.pmm, s.hhdm);
    CHECK(freec(&s) == f0, "destroy root");
    sim_free(&s);
}

static void test_huge_pages(void)
{
    printf("[test] 2 MiB huge-page map / translate / coexistence\n");
    struct sim s; sim_init(&s);
    uint64_t f0 = freec(&s);

    struct addr_space as;
    CHECK(vmm_create(&as, &s.pmm, s.hhdm) == VMM_OK, "create");
    CHECK(freec(&s) == f0 - 1, "root allocated");

    uint64_t va = 0x40000000, pa = 0x200000; /* both 2 MiB aligned */
    CHECK(vmm_map_2mb(&as, va, pa, VMM_WRITE, &s.pmm, s.hhdm) == VMM_OK,
          "huge map");
    CHECK(freec(&s) == f0 - 3, "huge map builds pdpt + pd, leaf in PD (no PT)");

    uint64_t out = 0;
    CHECK(vmm_translate(&as, va, &out, s.hhdm) && out == pa, "translate base");
    CHECK(vmm_translate(&as, va + 0x123, &out, s.hhdm) && out == pa + 0x123,
          "translate offset within huge page");
    CHECK(vmm_translate(&as, va + 0x1FFFFF, &out, s.hhdm) && out == pa + 0x1FFFFF,
          "translate top of huge page");

    /* Alignment and coexistence errors. */
    CHECK(vmm_map_2mb(&as, va + 0x1000, pa, VMM_WRITE, &s.pmm, s.hhdm)
              == VMM_ERR_ALIGN, "unaligned va rejected");
    CHECK(vmm_map_2mb(&as, va + 0x200000ULL, pa + 0x1000, VMM_WRITE, &s.pmm, s.hhdm)
              == VMM_ERR_ALIGN, "unaligned pa rejected");
    CHECK(vmm_map_2mb(&as, va, pa, VMM_WRITE, &s.pmm, s.hhdm) == VMM_ERR_EXISTS,
          "remapping the same huge page is rejected");
    CHECK(vmm_map(&as, va + 0x3000, 0x500000, VMM_WRITE, &s.pmm, s.hhdm)
              == VMM_ERR_EXISTS, "4 KiB map into a huge region is rejected");

    vmm_destroy(&as, &s.pmm, s.hhdm);
    CHECK(freec(&s) == f0, "destroy frees tables, not the huge data frame");
    sim_free(&s);
}

int main(void)
{
    test_map_translate();
    test_unmap_reclaim();
    test_separate_subtrees();
    test_map_range();
    test_huge_pages();

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    if (g_failures) { printf("RESULT: FAIL\n"); return 1; }
    printf("RESULT: PASS\n");
    return 0;
}
