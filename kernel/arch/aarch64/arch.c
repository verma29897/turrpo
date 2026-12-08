/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "arch.h"
#include "exceptions.h"
#include "serial.h"

void arch_early_init(void)
{
    /* QEMU virt provides PL011 at 0x09000000. Interrupts remain masked
       until the vector table and GIC driver are implemented. */
    __asm__ volatile ("msr daifset, #0xf" ::: "memory");
    exception_init();
}
void arch_halt_forever(void)
{
    for (;;) __asm__ volatile ("wfi" ::: "memory");
}
const char *arch_name(void) { return "AArch64"; }
