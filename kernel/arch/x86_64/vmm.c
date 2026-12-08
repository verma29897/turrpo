/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "vmm.h"
#include "pmm.h"
#include "serial.h"
#include <stdint.h>
#include <stddef.h>

#define VMM_ENTRIES 512
/* Physical address field of a page-table entry: bits 12..51. */
#define VMM_ADDR_MASK 0x000ffffffffff000ULL

/* x86_64 page-table entry bits. */
#define PTE_P  (1ULL << 0)  /* present */
#define PTE_RW (1ULL << 1)  /* writable */
#define PTE_US (1ULL << 2)  /* user */
#define PTE_PS (1ULL << 7)  /* page size (huge page at PD/PDPT level) */
#define PTE_G  (1ULL << 8)  /* global */
#define PTE_NX (1ULL << 63) /* no-execute (requires EFER.NXE when active) */

static inline uint64_t idx_pml4(uint64_t va) { return (va >> 39) & 0x1ff; }
static inline uint64_t idx_pdpt(uint64_t va) { return (va >> 30) & 0x1ff; }
static inline uint64_t idx_pd(uint64_t va)   { return (va >> 21) & 0x1ff; }
static inline uint64_t idx_pt(uint64_t va)   { return (va >> 12) & 0x1ff; }

static inline uint64_t *table_ptr(uint64_t phys, uint64_t hhdm)
{
    return (uint64_t *)(uintptr_t)(phys + hhdm);
}

#if defined(VMM_HOST_TEST)
static inline void vmm_invlpg(uint64_t va) { (void)va; }
static inline void vmm_load_cr3(uint64_t v) { (void)v; }
static inline uint64_t vmm_read_cr3(void) { return 0; }
static inline void vmm_enable_nxe(void) { }
#else
static inline void vmm_invlpg(uint64_t va)
{
    __asm__ volatile ("invlpg (%0)" : : "r"(va) : "memory");
}
static inline void vmm_load_cr3(uint64_t v)
{
    __asm__ volatile ("mov %0, %%cr3" : : "r"(v) : "memory");
}
static inline uint64_t vmm_read_cr3(void)
{
    uint64_t v;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(v));
    return v;
}
/* Set EFER.NXE (bit 11) so page-table entries may use the no-execute bit 63.
 * Without it, a set bit 63 is a reserved-bit violation and every access to such
 * a page faults. Must run before switching to tables that use NX. */
static inline void vmm_enable_nxe(void)
{
    uint32_t lo, hi;
    __asm__ volatile ("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000080u));
    lo |= (1u << 11);
    __asm__ volatile ("wrmsr" : : "c"(0xC0000080u), "a"(lo), "d"(hi));
}
#endif

/* 2 MiB physical address field of a PDE (bits 21..51). */
#define VMM_ADDR_MASK_2M 0x000fffffffe00000ULL
#define VMM_HUGE_2M      0x200000ULL

static uint64_t leaf_flags(uint64_t flags)
{
    uint64_t p = PTE_P;
    if (flags & VMM_WRITE)  p |= PTE_RW;
    if (flags & VMM_USER)   p |= PTE_US;
    if (flags & VMM_GLOBAL) p |= PTE_G;
    if (!(flags & VMM_EXEC)) p |= PTE_NX;
    return p;
}

static void zero_table(uint64_t *t)
{
    for (int i = 0; i < VMM_ENTRIES; ++i) t[i] = 0;
}

/* Return the next-level table referenced by table[index], allocating and
 * linking it when absent and create != 0. On failure returns NULL and sets
 * *err. intermediate carries the RW/US bits to grant on a freshly linked
 * table so the leaf remains reachable and writable. */
static uint64_t *next_table(uint64_t *table, uint64_t index, int create,
                            uint64_t intermediate, struct pmm *pmm,
                            uint64_t hhdm, enum vmm_result *err)
{
    uint64_t e = table[index];
    if (e & PTE_P) {
        if (e & PTE_PS) { *err = VMM_ERR_EXISTS; return NULL; } /* huge mapping */
        return table_ptr(e & VMM_ADDR_MASK, hhdm);
    }
    if (!create) { *err = VMM_ERR_NOTMAP; return NULL; }

    uint64_t frame = pmm_alloc_page(pmm);
    if (frame == PMM_NULL) { *err = VMM_ERR_NOMEM; return NULL; }
    uint64_t *nt = table_ptr(frame, hhdm);
    zero_table(nt);
    table[index] = (frame & VMM_ADDR_MASK) | PTE_P | intermediate;
    return nt;
}

enum vmm_result vmm_create(struct addr_space *as, struct pmm *pmm, uint64_t hhdm)
{
    if (!as) return VMM_ERR_INVAL;
    uint64_t frame = pmm_alloc_page(pmm);
    if (frame == PMM_NULL) return VMM_ERR_NOMEM;
    zero_table(table_ptr(frame, hhdm));
    as->root_phys = frame;
    return VMM_OK;
}

enum vmm_result vmm_map(struct addr_space *as, uint64_t va, uint64_t pa,
                        uint64_t flags, struct pmm *pmm, uint64_t hhdm)
{
    if (!as || !as->root_phys) return VMM_ERR_INVAL;
    if ((va & (PMM_PAGE_SIZE - 1)) || (pa & (PMM_PAGE_SIZE - 1)))
        return VMM_ERR_ALIGN;

    uint64_t inter = PTE_RW | ((flags & VMM_USER) ? PTE_US : 0);
    enum vmm_result err = VMM_OK;

    uint64_t *pml4 = table_ptr(as->root_phys, hhdm);
    uint64_t *pdpt = next_table(pml4, idx_pml4(va), 1, inter, pmm, hhdm, &err);
    if (!pdpt) return err;
    uint64_t *pd = next_table(pdpt, idx_pdpt(va), 1, inter, pmm, hhdm, &err);
    if (!pd) return err;
    uint64_t *pt = next_table(pd, idx_pd(va), 1, inter, pmm, hhdm, &err);
    if (!pt) return err;

    uint64_t i = idx_pt(va);
    if (pt[i] & PTE_P) return VMM_ERR_EXISTS;
    pt[i] = (pa & VMM_ADDR_MASK) | leaf_flags(flags);
    vmm_invlpg(va);
    return VMM_OK;
}

enum vmm_result vmm_map_range(struct addr_space *as, uint64_t va, uint64_t pa,
                              uint64_t count, uint64_t flags, struct pmm *pmm,
                              uint64_t hhdm)
{
    for (uint64_t k = 0; k < count; ++k) {
        enum vmm_result r = vmm_map(as, va + k * PMM_PAGE_SIZE,
                                    pa + k * PMM_PAGE_SIZE, flags, pmm, hhdm);
        if (r != VMM_OK) return r;
    }
    return VMM_OK;
}

enum vmm_result vmm_map_2mb(struct addr_space *as, uint64_t va, uint64_t pa,
                            uint64_t flags, struct pmm *pmm, uint64_t hhdm)
{
    if (!as || !as->root_phys) return VMM_ERR_INVAL;
    if ((va & (VMM_HUGE_2M - 1)) || (pa & (VMM_HUGE_2M - 1)))
        return VMM_ERR_ALIGN;

    uint64_t inter = PTE_RW | ((flags & VMM_USER) ? PTE_US : 0);
    enum vmm_result err = VMM_OK;

    uint64_t *pml4 = table_ptr(as->root_phys, hhdm);
    uint64_t *pdpt = next_table(pml4, idx_pml4(va), 1, inter, pmm, hhdm, &err);
    if (!pdpt) return err;
    uint64_t *pd = next_table(pdpt, idx_pdpt(va), 1, inter, pmm, hhdm, &err);
    if (!pd) return err;

    uint64_t i = idx_pd(va);
    if (pd[i] & PTE_P) return VMM_ERR_EXISTS;
    pd[i] = (pa & VMM_ADDR_MASK_2M) | leaf_flags(flags) | PTE_PS;
    vmm_invlpg(va);
    return VMM_OK;
}

static int table_empty(const uint64_t *t)
{
    for (int i = 0; i < VMM_ENTRIES; ++i)
        if (t[i] & PTE_P) return 0;
    return 1;
}

enum vmm_result vmm_unmap(struct addr_space *as, uint64_t va, struct pmm *pmm,
                          uint64_t hhdm)
{
    if (!as || !as->root_phys) return VMM_ERR_INVAL;
    if (va & (PMM_PAGE_SIZE - 1)) return VMM_ERR_ALIGN;

    uint64_t *pml4 = table_ptr(as->root_phys, hhdm);
    uint64_t e4 = pml4[idx_pml4(va)];
    if (!(e4 & PTE_P) || (e4 & PTE_PS)) return VMM_ERR_NOTMAP;
    uint64_t *pdpt = table_ptr(e4 & VMM_ADDR_MASK, hhdm);
    uint64_t e3 = pdpt[idx_pdpt(va)];
    if (!(e3 & PTE_P) || (e3 & PTE_PS)) return VMM_ERR_NOTMAP;
    uint64_t *pd = table_ptr(e3 & VMM_ADDR_MASK, hhdm);
    uint64_t e2 = pd[idx_pd(va)];
    if (!(e2 & PTE_P) || (e2 & PTE_PS)) return VMM_ERR_NOTMAP;
    uint64_t *pt = table_ptr(e2 & VMM_ADDR_MASK, hhdm);

    uint64_t i = idx_pt(va);
    if (!(pt[i] & PTE_P)) return VMM_ERR_NOTMAP;
    pt[i] = 0;
    vmm_invlpg(va);

    /* Reclaim page tables that have become empty, bottom-up. */
    if (table_empty(pt)) {
        pmm_free_page(pmm, e2 & VMM_ADDR_MASK);
        pd[idx_pd(va)] = 0;
        if (table_empty(pd)) {
            pmm_free_page(pmm, e3 & VMM_ADDR_MASK);
            pdpt[idx_pdpt(va)] = 0;
            if (table_empty(pdpt)) {
                pmm_free_page(pmm, e4 & VMM_ADDR_MASK);
                pml4[idx_pml4(va)] = 0;
            }
        }
    }
    return VMM_OK;
}

int vmm_translate(struct addr_space *as, uint64_t va, uint64_t *pa_out,
                  uint64_t hhdm)
{
    if (!as || !as->root_phys) return 0;

    uint64_t *pml4 = table_ptr(as->root_phys, hhdm);
    uint64_t e = pml4[idx_pml4(va)];
    if (!(e & PTE_P)) return 0;

    uint64_t *pdpt = table_ptr(e & VMM_ADDR_MASK, hhdm);
    e = pdpt[idx_pdpt(va)];
    if (!(e & PTE_P)) return 0;
    if (e & PTE_PS) { /* 1 GiB page */
        if (pa_out) *pa_out = (e & 0x000fffffc0000000ULL) | (va & 0x3fffffffULL);
        return 1;
    }

    uint64_t *pd = table_ptr(e & VMM_ADDR_MASK, hhdm);
    e = pd[idx_pd(va)];
    if (!(e & PTE_P)) return 0;
    if (e & PTE_PS) { /* 2 MiB page */
        if (pa_out) *pa_out = (e & 0x000fffffffe00000ULL) | (va & 0x1fffffULL);
        return 1;
    }

    uint64_t *pt = table_ptr(e & VMM_ADDR_MASK, hhdm);
    e = pt[idx_pt(va)];
    if (!(e & PTE_P)) return 0;
    if (pa_out) *pa_out = (e & VMM_ADDR_MASK) | (va & 0xfffULL);
    return 1;
}

static void free_level(uint64_t table_phys, int level, struct pmm *pmm,
                       uint64_t hhdm)
{
    uint64_t *t = table_ptr(table_phys, hhdm);
    if (level > 1) {
        for (int i = 0; i < VMM_ENTRIES; ++i) {
            uint64_t e = t[i];
            if ((e & PTE_P) && !(e & PTE_PS))
                free_level(e & VMM_ADDR_MASK, level - 1, pmm, hhdm);
        }
    }
    pmm_free_page(pmm, table_phys);
}

void vmm_destroy(struct addr_space *as, struct pmm *pmm, uint64_t hhdm)
{
    if (!as || !as->root_phys) return;
    free_level(as->root_phys, 4, pmm, hhdm);
    as->root_phys = 0;
}

void vmm_activate(const struct addr_space *as)
{
    vmm_load_cr3(as->root_phys);
}

const char *vmm_strerror(enum vmm_result r)
{
    switch (r) {
    case VMM_OK:          return "ok";
    case VMM_ERR_INVAL:   return "invalid argument";
    case VMM_ERR_ALIGN:   return "misaligned address";
    case VMM_ERR_NOMEM:   return "out of page-table memory";
    case VMM_ERR_EXISTS:  return "already mapped";
    case VMM_ERR_NOTMAP:  return "not mapped";
    }
    return "unknown";
}

#if !defined(VMM_HOST_TEST)
/* Boot-time, non-destructive self-test on live firmware memory: build a fresh
 * address space, map two pages with distinct permissions, confirm translation
 * (including in-page offset), confirm a guard gap stays unmapped, confirm a
 * double map is rejected, unmap with table reclamation, then destroy and
 * confirm every borrowed frame returned. CR3 is never touched. */
void vmm_init(struct pmm *pmm, uint64_t hhdm)
{
    serial_write("[VMM] x86_64 4-level paging self-test (no CR3 switch)\r\n");

    struct pmm_stats base = pmm_get_stats(pmm);
    struct addr_space as;
    if (vmm_create(&as, pmm, hhdm) != VMM_OK) {
        serial_write("[VMM][SELFTEST] FAIL: create\r\n");
        return;
    }

    const uint64_t va_hi = 0xffffffff80000000ULL; /* higher half */
    const uint64_t va_lo = 0x0000000000400000ULL; /* 4 MiB */
    const uint64_t va_guard = va_lo + PMM_PAGE_SIZE; /* intentionally unmapped */
    const uint64_t pa1 = 0x0000000000200000ULL;
    const uint64_t pa2 = 0x0000000000333000ULL;

    int ok = 1;
    uint64_t out = 0;
    ok &= vmm_map(&as, va_hi, pa1, VMM_WRITE | VMM_EXEC, pmm, hhdm) == VMM_OK;
    ok &= vmm_map(&as, va_lo, pa2, VMM_WRITE, pmm, hhdm) == VMM_OK;
    ok &= vmm_map(&as, va_hi, pa1, VMM_WRITE, pmm, hhdm) == VMM_ERR_EXISTS;
    ok &= vmm_translate(&as, va_hi, &out, hhdm) && out == pa1;
    ok &= vmm_translate(&as, va_lo | 0x123, &out, hhdm) && out == (pa2 | 0x123);
    ok &= vmm_translate(&as, va_guard, &out, hhdm) == 0; /* guard page */
    ok &= vmm_unmap(&as, va_hi, pmm, hhdm) == VMM_OK;
    ok &= vmm_unmap(&as, va_lo, pmm, hhdm) == VMM_OK;
    ok &= vmm_translate(&as, va_lo, &out, hhdm) == 0;

    vmm_destroy(&as, pmm, hhdm);
    struct pmm_stats after = pmm_get_stats(pmm);
    ok &= after.free_pages == base.free_pages; /* no page-table leak */

    serial_write(ok ? "[VMM][SELFTEST] PASS: map/translate/guard/unmap/reclaim\r\n"
                     : "[VMM][SELFTEST] FAIL: invariants\r\n");
    serial_write("[VMM] Paging ready (bootloader tables still active)\r\n");
}

/* Kernel image boundaries from the linker script (all 4 KiB aligned). */
extern char __kernel_start[];
extern char __kernel_text_end[];
extern char __kernel_data_start[];
extern char __kernel_end[];

/* The kernel's own address space. CR3 points here for the kernel's lifetime, so
 * it is never destroyed. */
static struct addr_space kernel_as;

static void vmm_put_hex(uint64_t v)
{
    static const char d[] = "0123456789abcdef";
    char buf[19] = "0x0000000000000000";
    for (unsigned i = 0; i < 16; ++i)
        buf[2 + i] = d[(v >> ((15u - i) * 4u)) & 0xfu];
    serial_write(buf);
}

void vmm_paging_activate(struct pmm *pmm, uint64_t hhdm, uint64_t usable_top)
{
    serial_write("[PAGING] Building kernel address space (own page tables)\r\n");

    if (vmm_create(&kernel_as, pmm, hhdm) != VMM_OK) {
        serial_write("[PAGING][SELFTEST] FAIL: cannot allocate PML4\r\n");
        return;
    }

    /* Map the HHDM over all usable physical memory with 2 MiB pages: cheap, and
     * enough to reach every frame the allocators hand out (page tables, heap,
     * thread stacks all live in usable RAM). */
    uint64_t top = (usable_top + (VMM_HUGE_2M - 1)) & ~(VMM_HUGE_2M - 1);
    for (uint64_t pa = 0; pa < top; pa += VMM_HUGE_2M) {
        enum vmm_result r = vmm_map_2mb(&kernel_as, hhdm + pa, pa,
                                        VMM_WRITE, pmm, hhdm);
        if (r != VMM_OK) {
            serial_write("[PAGING][SELFTEST] FAIL: HHDM map at pa=");
            vmm_put_hex(pa);
            serial_write(" (");
            serial_write(vmm_strerror(r));
            serial_write(")\r\n");
            return;
        }
    }

    /* Map the kernel image at its higher-half virtual addresses, W^X per
     * section, translating each page through the live tables to find its
     * physical frame (robust to however the bootloader laid it out). */
    struct addr_space current = { .root_phys = vmm_read_cr3() & VMM_ADDR_MASK };
    uint64_t kstart = (uint64_t)__kernel_start;
    uint64_t ktext  = (uint64_t)__kernel_text_end;
    uint64_t kdata  = (uint64_t)__kernel_data_start;
    uint64_t kend   = (uint64_t)__kernel_end;

    for (uint64_t va = kstart; va < kend; va += PMM_PAGE_SIZE) {
        uint64_t pa = 0;
        if (!vmm_translate(&current, va, &pa, hhdm)) {
            serial_write("[PAGING][SELFTEST] FAIL: kernel page not mapped va=");
            vmm_put_hex(va);
            serial_write("\r\n");
            return;
        }
        uint64_t flags;
        if (va < ktext)      flags = VMM_EXEC;            /* .text: RX */
        else if (va < kdata) flags = 0;                   /* .rodata: RO, NX */
        else                 flags = VMM_WRITE;           /* .data/.bss: RW, NX */
        enum vmm_result r = vmm_map(&kernel_as, va, pa & VMM_ADDR_MASK,
                                    flags, pmm, hhdm);
        if (r != VMM_OK) {
            serial_write("[PAGING][SELFTEST] FAIL: kernel map va=");
            vmm_put_hex(va);
            serial_write(" (");
            serial_write(vmm_strerror(r));
            serial_write(")\r\n");
            return;
        }
    }

    serial_write("[PAGING] HHDM 2MiB-mapped to ");
    vmm_put_hex(top);
    serial_write(", kernel image ");
    vmm_put_hex(kend - kstart);
    serial_write(" bytes; switching CR3\r\n");

    /* Enable NX support (our data/rodata/HHDM entries set the NX bit) before the
     * switch, then load the new tables. Interrupts are disabled here (early
     * boot), so no fault handler runs across the switch. */
    vmm_enable_nxe();
    vmm_activate(&kernel_as);

    /* Post-switch self-test: we are now executing from, and stacked on, the new
     * mappings. Confirm CR3, that translation works for kernel and HHDM virtual
     * addresses, and that the HHDM is writable end to end. */
    int ok = 1;
    uint64_t cr3 = vmm_read_cr3() & VMM_ADDR_MASK;
    ok &= (cr3 == kernel_as.root_phys);

    uint64_t pa = 0;
    ok &= vmm_translate(&kernel_as, kstart, &pa, hhdm);
    ok &= vmm_translate(&kernel_as, hhdm + 0x1000, &pa, hhdm) && pa == 0x1000;

    uint64_t scratch = pmm_alloc_page(pmm);
    if (scratch == PMM_NULL) {
        ok = 0;
    } else {
        volatile uint64_t *w = (volatile uint64_t *)(uintptr_t)(scratch + hhdm);
        *w = 0xCAFEBABEDEADBEEFULL;
        ok &= (*w == 0xCAFEBABEDEADBEEFULL);
        pmm_free_page(pmm, scratch);
    }

    serial_write(ok ? "[PAGING][SELFTEST] PASS: running on kernel page tables, CR3="
                    : "[PAGING][SELFTEST] FAIL: post-switch checks, CR3=");
    vmm_put_hex(cr3);
    serial_write("\r\n");
}

uint64_t vmm_kernel_root(void)
{
    return kernel_as.root_phys;
}

enum vmm_result vmm_create_user_space(struct addr_space *as, struct pmm *pmm,
                                      uint64_t hhdm)
{
    if (!kernel_as.root_phys) return VMM_ERR_INVAL; /* paging not activated */
    enum vmm_result r = vmm_create(as, pmm, hhdm);
    if (r != VMM_OK) return r;
    /* Share the kernel's higher half: PML4 entries 256..511 cover every address
     * at or above 0xffff800000000000 (HHDM and the kernel image). Copying the
     * entries shares the underlying tables by reference. */
    uint64_t *upml4 = table_ptr(as->root_phys, hhdm);
    uint64_t *kpml4 = table_ptr(kernel_as.root_phys, hhdm);
    for (int i = 256; i < VMM_ENTRIES; ++i)
        upml4[i] = kpml4[i];
    return VMM_OK;
}
#endif
