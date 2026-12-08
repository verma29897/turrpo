/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#ifndef TURRPO_IRQ_H
#define TURRPO_IRQ_H

#include <stdint.h>

#define IRQ_LINE_COUNT 16u
#define IRQ_VECTOR_BASE 32u /* IRQ 0 -> vector 32 */
#define IRQ_TIMER 0u        /* PIT / periodic timer is line 0 */

/* A device interrupt handler. `irq` is the line (0-15) being serviced. */
typedef void (*irq_handler_t)(uint8_t irq);

/* Remap the PIC to vectors 32-47, mask every line, and install the IDT gates.
 * Must run with interrupts disabled (typically from arch_early_init). */
void irq_init(void);

/* Register (or clear, with NULL) the handler for one line. Registering does not
 * unmask; call irq_unmask once the handler is in place. */
void irq_register_handler(uint8_t irq, irq_handler_t handler);

/* Allow / block delivery of one line at the PIC. */
void irq_unmask(uint8_t irq);
void irq_mask(uint8_t irq);

#endif /* TURRPO_IRQ_H */
