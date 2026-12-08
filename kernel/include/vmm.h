/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#ifndef TURRPO_VMM_H
#define TURRPO_VMM_H

#include <stdint.h>
#include "pmm.h"

/* Architecture-neutral mapping permissions; the arch layer translates these to
 * real page-table bits. A mapping is always readable/present. */
enum {
    VMM_WRITE  = 1u << 0, /* writable */
    VMM_USER   = 1u << 1, /* user-accessible */
    VMM_EXEC   = 1u << 2, /* executable (otherwise mapped no-execute) */
    VMM_GLOBAL = 1u << 3  /* global (not flushed on CR3 reload) */
};

enum vmm_result {
    VMM_OK = 0,
    VMM_ERR_INVAL,   /* bad argument (e.g. null address space) */
    VMM_ERR_ALIGN,   /* va or pa not page-aligned */
    VMM_ERR_NOMEM,   /* page-table frame allocation failed */
    VMM_ERR_EXISTS,  /* va already mapped */
    VMM_ERR_NOTMAP   /* va not mapped (unmap/translate) */
};

struct addr_space {
    uint64_t root_phys; /* physical address of the top-level table */
};

/* Allocate and zero a fresh top-level table. */
enum vmm_result vmm_create(struct addr_space *as, struct pmm *pmm, uint64_t hhdm);

/* Free every page-table frame of the address space (not the mapped data
 * frames, which remain the caller's responsibility). */
void vmm_destroy(struct addr_space *as, struct pmm *pmm, uint64_t hhdm);

/* Map one page va -> pa with the given VMM_* permission flags. */
enum vmm_result vmm_map(struct addr_space *as, uint64_t va, uint64_t pa,
                        uint64_t flags, struct pmm *pmm, uint64_t hhdm);

/* Map one 2 MiB huge page va -> pa (both must be 2 MiB aligned). Used to build
 * the HHDM cheaply at activation; vmm_translate already understands huge PDEs. */
enum vmm_result vmm_map_2mb(struct addr_space *as, uint64_t va, uint64_t pa,
                            uint64_t flags, struct pmm *pmm, uint64_t hhdm);

/* Map `count` consecutive pages starting at va -> pa. On the first failure it
 * returns the error, leaving the pages mapped so far in place. */
enum vmm_result vmm_map_range(struct addr_space *as, uint64_t va, uint64_t pa,
                              uint64_t count, uint64_t flags, struct pmm *pmm,
                              uint64_t hhdm);

/* Unmap one page and reclaim any page tables that become empty. */
enum vmm_result vmm_unmap(struct addr_space *as, uint64_t va, struct pmm *pmm,
                          uint64_t hhdm);

/* Resolve va to its physical address. Returns 1 and writes *pa_out (including
 * the in-page offset) if mapped, else 0. Handles 2 MiB/1 GiB huge pages. */
int vmm_translate(struct addr_space *as, uint64_t va, uint64_t *pa_out,
                  uint64_t hhdm);

const char *vmm_strerror(enum vmm_result r);

/* Boot-time bring-up: runs a non-destructive paging self-test on live memory.
 * Does NOT load CR3 -- the kernel keeps running on the bootloader's tables. */
void vmm_init(struct pmm *pmm, uint64_t hhdm);

/* Load this address space into the MMU (writes CR3). Enabling EFER.NXE first is
 * the caller's responsibility when any mapping uses the no-execute bit. */
void vmm_activate(const struct addr_space *as);

/* Create a user address space: a fresh table whose higher half shares the
 * kernel's mappings (so the kernel, its stacks and the HHDM stay reachable
 * after a ring3->ring0 trap) and whose lower half is empty for user mappings.
 * Must be called after vmm_paging_activate. Because the kernel tables are shared
 * by reference, do NOT vmm_destroy a space made this way. x86_64 kernel only. */
enum vmm_result vmm_create_user_space(struct addr_space *as, struct pmm *pmm,
                                      uint64_t hhdm);

/* Physical root of the kernel address space (for CR3 restore). 0 before
 * vmm_paging_activate. */
uint64_t vmm_kernel_root(void);

/* Build a kernel address space that faithfully maps the running kernel (W^X per
 * section) and the HHDM over [0, usable_top) with 2 MiB pages, enable EFER.NXE,
 * switch CR3 onto it, and run a post-switch self-test. After this returns the
 * kernel runs on its own page tables instead of the bootloader's. Prints
 * [PAGING][SELFTEST] PASS or FAIL. x86_64 kernel build only. */
void vmm_paging_activate(struct pmm *pmm, uint64_t hhdm, uint64_t usable_top);

#endif /* TURRPO_VMM_H */
