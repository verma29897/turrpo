/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#ifndef TURRPO_GDT_H
#define TURRPO_GDT_H

#include <stdint.h>

/* Selectors into the GDT this module installs. The code selector is what the
 * IDT gates are tagged with (exception_init/irq_init read CS at install time,
 * so they pick this up automatically once gdt_init has run). */
#define GDT_KERNEL_CODE 0x08u
#define GDT_KERNEL_DATA 0x10u
#define GDT_USER_CODE   0x1Bu /* index 3, RPL 3 */
#define GDT_USER_DATA   0x23u /* index 4, RPL 3 */
#define GDT_TSS         0x28u /* index 5 (occupies indexes 5 and 6) */

/* IST slot (1-based, as the CPU numbers them) used for #DF. */
#define GDT_IST_DF 1u

/* Install the kernel GDT, load the TSS, and reload the segment registers.
 * After this returns, CS == GDT_KERNEL_CODE and the data segments are
 * GDT_KERNEL_DATA. Must run with interrupts disabled. */
void gdt_init(void);

/* Set the TSS RSP0: the kernel stack the CPU switches to on a ring3 -> ring0
 * transition (interrupt or syscall). Update it before entering user mode so
 * traps land on a valid kernel stack. The CPU re-reads RSP0 from the TSS on
 * each transition, so a plain store takes effect without reloading TR. */
void tss_set_rsp0(uint64_t rsp0);

#endif /* TURRPO_GDT_H */
