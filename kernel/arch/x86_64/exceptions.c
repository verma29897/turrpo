/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "exceptions.h"
#include "serial.h"
#include "arch.h"
#include "gdt.h"
#include <stdint.h>

struct __attribute__((packed)) idt_entry {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t ist;
    uint8_t attributes;
    uint16_t offset_mid;
    uint32_t offset_high;
    uint32_t reserved;
};
struct __attribute__((packed)) idtr {
    uint16_t limit;
    uint64_t base;
};
static struct idt_entry idt[256];

#define DECL_ISR(n) extern void isr##n(void)
DECL_ISR(0); DECL_ISR(1); DECL_ISR(2); DECL_ISR(3);
DECL_ISR(4); DECL_ISR(5); DECL_ISR(6); DECL_ISR(7);
DECL_ISR(8); DECL_ISR(9); DECL_ISR(10); DECL_ISR(11);
DECL_ISR(12); DECL_ISR(13); DECL_ISR(14); DECL_ISR(15);
DECL_ISR(16); DECL_ISR(17); DECL_ISR(18); DECL_ISR(19);
DECL_ISR(20); DECL_ISR(21); DECL_ISR(22); DECL_ISR(23);
DECL_ISR(24); DECL_ISR(25); DECL_ISR(26); DECL_ISR(27);
DECL_ISR(28); DECL_ISR(29); DECL_ISR(30); DECL_ISR(31);

static void *const isr_table[32] = {
    isr0,isr1,isr2,isr3,isr4,isr5,isr6,isr7,
    isr8,isr9,isr10,isr11,isr12,isr13,isr14,isr15,
    isr16,isr17,isr18,isr19,isr20,isr21,isr22,isr23,
    isr24,isr25,isr26,isr27,isr28,isr29,isr30,isr31
};

void idt_set_gate(unsigned int vector, void *handler, uint8_t ist, uint8_t dpl)
{
    uint64_t address = (uint64_t)handler;
    uint16_t cs;
    __asm__ volatile ("mov %%cs, %0" : "=r"(cs));
    idt[vector].offset_low = (uint16_t)address;
    idt[vector].selector = cs;
    idt[vector].ist = (uint8_t)(ist & 0x7u);
    /* P=1, DPL, interrupt-gate type (0xE); DPL in bits 5-6. */
    idt[vector].attributes = (uint8_t)(0x8eu | ((dpl & 0x3u) << 5));
    idt[vector].offset_mid = (uint16_t)(address >> 16);
    idt[vector].offset_high = (uint32_t)(address >> 32);
    idt[vector].reserved = 0;
}

/* Vector 8 is #DF (double fault); route it onto IST1 so it is serviced on a
 * known-good private stack (see gdt.c) even if the kernel stack is bad. */
#define IDT_VECTOR_DOUBLE_FAULT 8u

void exception_init(void)
{
    for (unsigned int i = 0; i < 32; ++i) {
        uint8_t ist = (i == IDT_VECTOR_DOUBLE_FAULT) ? GDT_IST_DF : 0u;
        idt_set_gate(i, isr_table[i], ist, 0u);
    }
    struct idtr descriptor = { .limit = (uint16_t)(sizeof(idt) - 1), .base = (uint64_t)idt };
    __asm__ volatile ("lidt %0" : : "m"(descriptor) : "memory");
}

static void write_hex(uint64_t value)
{
    static const char digits[] = "0123456789abcdef";
    char buffer[19] = "0x0000000000000000";
    for (unsigned int i = 0; i < 16; ++i)
        buffer[2 + i] = digits[(value >> ((15u - i) * 4u)) & 0xfu];
    serial_write(buffer);
}

__attribute__((noreturn))
void x86_64_exception_dispatch(uint64_t vector, uint64_t error_code)
{
    serial_write("\n[TURRPO PANIC] x86_64 CPU exception vector=");
    write_hex(vector);
    serial_write(" error=");
    write_hex(error_code);
    serial_write("\nSystem halted.\n");
    arch_halt_forever();
}
