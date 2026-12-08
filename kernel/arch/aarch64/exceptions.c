/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "exceptions.h"
#include "serial.h"
#include "arch.h"
#include <stdint.h>

extern void aarch64_vector_table(void);

void exception_init(void)
{
    uint64_t current_el;
    __asm__ volatile ("mrs %0, CurrentEL" : "=r"(current_el));
    current_el = (current_el >> 2) & 3u;
    if (current_el != 1u) {
        serial_write("[CPU] AArch64 exception vectors not installed: expected EL1\n");
        return;
    }
    uint64_t vector_address = (uint64_t)&aarch64_vector_table;
    __asm__ volatile (
        "msr VBAR_EL1, %0\n"
        "isb\n"
        : : "r"(vector_address) : "memory"
    );
    serial_write("[CPU] AArch64 VBAR_EL1 vector table installed\n");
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
void aarch64_exception_dispatch(void)
{
    uint64_t esr, elr, far;
    __asm__ volatile ("mrs %0, ESR_EL1" : "=r"(esr));
    __asm__ volatile ("mrs %0, ELR_EL1" : "=r"(elr));
    __asm__ volatile ("mrs %0, FAR_EL1" : "=r"(far));
    serial_write("\n[TURRPO PANIC] AArch64 exception\nESR_EL1=");
    write_hex(esr);
    serial_write(" ELR_EL1=");
    write_hex(elr);
    serial_write(" FAR_EL1=");
    write_hex(far);
    serial_write("\nSystem halted.\n");
    arch_halt_forever();
}
