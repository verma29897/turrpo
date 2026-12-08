/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#ifndef TURRPO_MM_H
#define TURRPO_MM_H

#include <stdint.h>

/* Memory-management bring-up: reads the Limine memory map and HHDM offset,
 * initializes the physical frame allocator, and reports a summary. Called once
 * from kernel_main after architecture early-init. On a fatal inconsistency it
 * halts the CPU rather than continuing with an unusable allocator. */

struct pmm;

void mm_init(void);

/* The kernel's global physical allocator (valid after mm_init). */
struct pmm *mm_pmm(void);

/* The HHDM (higher-half direct map) offset: physical P is reachable at P + this
 * offset. Valid after mm_init. */
uint64_t mm_hhdm(void);

#endif /* TURRPO_MM_H */
