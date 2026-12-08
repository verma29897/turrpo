/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "irq.h"
#include "exceptions.h"
#include "serial.h"
#include <stdint.h>

/* 8259 PIC ports. */
#define PIC1_CMD  0x20u
#define PIC1_DATA 0x21u
#define PIC2_CMD  0xA0u
#define PIC2_DATA 0xA1u

#define PIC_EOI   0x20u /* end-of-interrupt command */

/* ICW / OCW bits used during initialization. */
#define ICW1_INIT 0x11u /* edge-triggered, cascade, expect ICW4 */
#define ICW4_8086 0x01u /* 8086/88 mode */

#define PIC_READ_ISR 0x0Bu /* OCW3: select in-service register for a subsequent read */

static inline void outb(uint16_t port, uint8_t value)
{
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}
static inline uint8_t inb(uint16_t port)
{
    uint8_t value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}
/* A short delay for older PICs between command writes. Writing to the unused
 * port 0x80 is the conventional, side-effect-free way to burn an I/O cycle. */
static inline void io_wait(void) { outb(0x80u, 0u); }

static irq_handler_t handlers[IRQ_LINE_COUNT];

/* Declared in irq_stubs.S: one entry stub per IRQ vector 32-47. */
#define DECL_IRQ(n) extern void irq_stub_##n(void)
DECL_IRQ(0);  DECL_IRQ(1);  DECL_IRQ(2);  DECL_IRQ(3);
DECL_IRQ(4);  DECL_IRQ(5);  DECL_IRQ(6);  DECL_IRQ(7);
DECL_IRQ(8);  DECL_IRQ(9);  DECL_IRQ(10); DECL_IRQ(11);
DECL_IRQ(12); DECL_IRQ(13); DECL_IRQ(14); DECL_IRQ(15);

static void *const irq_stub_table[IRQ_LINE_COUNT] = {
    irq_stub_0,  irq_stub_1,  irq_stub_2,  irq_stub_3,
    irq_stub_4,  irq_stub_5,  irq_stub_6,  irq_stub_7,
    irq_stub_8,  irq_stub_9,  irq_stub_10, irq_stub_11,
    irq_stub_12, irq_stub_13, irq_stub_14, irq_stub_15
};

static void pic_remap(void)
{
    /* Preserve nothing: we mask everything after remapping anyway. */
    outb(PIC1_CMD, ICW1_INIT); io_wait();
    outb(PIC2_CMD, ICW1_INIT); io_wait();
    outb(PIC1_DATA, IRQ_VECTOR_BASE);      io_wait(); /* master -> 0x20 */
    outb(PIC2_DATA, IRQ_VECTOR_BASE + 8u); io_wait(); /* slave  -> 0x28 */
    outb(PIC1_DATA, 0x04u); io_wait(); /* master: slave is on IRQ2 */
    outb(PIC2_DATA, 0x02u); io_wait(); /* slave: cascade identity */
    outb(PIC1_DATA, ICW4_8086); io_wait();
    outb(PIC2_DATA, ICW4_8086); io_wait();
    /* Mask every line; drivers unmask the ones they use. */
    outb(PIC1_DATA, 0xFFu);
    outb(PIC2_DATA, 0xFFu);
}

void irq_mask(uint8_t irq)
{
    if (irq >= IRQ_LINE_COUNT) return;
    uint16_t port = (irq < 8u) ? PIC1_DATA : PIC2_DATA;
    uint8_t bit = (uint8_t)(1u << (irq & 7u));
    outb(port, (uint8_t)(inb(port) | bit));
}

void irq_unmask(uint8_t irq)
{
    if (irq >= IRQ_LINE_COUNT) return;
    /* An IRQ on the slave (8-15) only reaches the CPU if the cascade line
     * (IRQ2 on the master) is also unmasked. */
    if (irq >= 8u) {
        uint8_t m = inb(PIC1_DATA);
        outb(PIC1_DATA, (uint8_t)(m & (uint8_t)~(1u << 2)));
    }
    uint16_t port = (irq < 8u) ? PIC1_DATA : PIC2_DATA;
    uint8_t bit = (uint8_t)(1u << (irq & 7u));
    outb(port, (uint8_t)(inb(port) & (uint8_t)~bit));
}

void irq_register_handler(uint8_t irq, irq_handler_t handler)
{
    if (irq >= IRQ_LINE_COUNT) return;
    handlers[irq] = handler;
}

/* Read a PIC's in-service register, to tell a real IRQ from a spurious one. */
static uint8_t pic_read_isr(uint16_t cmd_port)
{
    outb(cmd_port, PIC_READ_ISR);
    return inb(cmd_port);
}

static void pic_send_eoi(uint8_t irq)
{
    if (irq >= 8u) outb(PIC2_CMD, PIC_EOI); /* slave first */
    outb(PIC1_CMD, PIC_EOI);
}

/* Called from irq_stubs.S with the vector number. Dispatches to the registered
 * handler and acknowledges the PIC. Handles the two classic spurious cases
 * (IRQ7 on the master, IRQ15 on the slave) without wedging the controller. */
void x86_64_irq_dispatch(uint64_t vector)
{
    uint8_t irq = (uint8_t)(vector - IRQ_VECTOR_BASE);
    if (irq >= IRQ_LINE_COUNT) return; /* not one of ours; ignore */

    /* Spurious master IRQ7: if ISR bit 7 is clear, no real interrupt occurred;
     * do not send EOI (the PIC never raised one to acknowledge). */
    if (irq == 7u && (pic_read_isr(PIC1_CMD) & (1u << 7)) == 0u)
        return;
    /* Spurious slave IRQ15: ISR bit 7 of the slave clear. The master still
     * registered the cascade, so EOI the master only. */
    if (irq == 15u && (pic_read_isr(PIC2_CMD) & (1u << 7)) == 0u) {
        outb(PIC1_CMD, PIC_EOI);
        return;
    }

    /* Acknowledge the PIC before running the handler. Handlers run with IF
     * clear (interrupt gate), so no same-line reentry occurs meanwhile; sending
     * EOI first means a handler that does not return promptly — e.g. the timer
     * handler context-switching to another thread — does not block delivery of
     * subsequent interrupts once IF is restored. */
    pic_send_eoi(irq);

    irq_handler_t h = handlers[irq];
    if (h) h(irq);
}

void irq_init(void)
{
    for (unsigned i = 0; i < IRQ_LINE_COUNT; ++i) handlers[i] = 0;
    pic_remap();
    for (unsigned i = 0; i < IRQ_LINE_COUNT; ++i)
        idt_set_gate(IRQ_VECTOR_BASE + i, irq_stub_table[i], 0u, 0u);
    serial_write("[IRQ] 8259 PIC remapped to vectors 32-47, all lines masked\r\n");
}
