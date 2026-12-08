/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#ifndef TURRPO_EXCEPTIONS_H
#define TURRPO_EXCEPTIONS_H
#include <stdint.h>

/* Install the CPU exception gates (vectors 0-31) and load the IDT. */
void exception_init(void);

/* Install one IDT gate. Shared with the IRQ and syscall modules so their vectors
 * land in the same table. `ist` is the 1-based Interrupt Stack Table slot (0 =
 * use the current stack). `dpl` is the privilege level allowed to invoke the
 * gate via software interrupt: 0 for CPU/IRQ vectors, 3 for the syscall vector
 * so ring-3 code may call it. The gate is an interrupt gate, so the CPU clears
 * IF on entry. The selector is the live CS (the kernel code selector once
 * gdt_init has run). */
void idt_set_gate(unsigned int vector, void *handler, uint8_t ist, uint8_t dpl);

#endif
