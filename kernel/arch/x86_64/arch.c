/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "arch.h"
#include "exceptions.h"
#include "gdt.h"
#include "irq.h"
#include "syscall.h"
#include "serial.h"

void arch_early_init(void)
{
    /* Interrupts stay disabled through descriptor-table setup; the timer
       self-test (after memory is up) is the first code to enable them. Order
       matters: the GDT must be live before the IDT/IRQ gates are installed, so
       they are tagged with the kernel code selector this GDT defines. */
    __asm__ volatile ("cli" ::: "memory");
    gdt_init();
    serial_write("[CPU] x86_64 GDT+TSS installed (kernel CS=0x08, TR loaded)\r\n");
    exception_init();
    serial_write("[CPU] x86_64 IDT installed for vectors 0-31\r\n");
    irq_init();
    syscall_init();
}

void arch_halt_forever(void)
{
    for (;;) __asm__ volatile ("cli; hlt" ::: "memory");
}

const char *arch_name(void) { return "x86_64"; }
