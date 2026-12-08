/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "serial.h"
#include <stdint.h>

/* QEMU virt PL011 UART0. Real hardware must discover UART via ACPI/DTB. */
#define PL011_BASE 0x09000000UL
#define UARTDR (*(volatile uint32_t *)(PL011_BASE + 0x00))
#define UARTFR (*(volatile uint32_t *)(PL011_BASE + 0x18))
#define UARTIBRD (*(volatile uint32_t *)(PL011_BASE + 0x24))
#define UARTFBRD (*(volatile uint32_t *)(PL011_BASE + 0x28))
#define UARTLCR_H (*(volatile uint32_t *)(PL011_BASE + 0x2C))
#define UARTCR (*(volatile uint32_t *)(PL011_BASE + 0x30))
#define UARTIMSC (*(volatile uint32_t *)(PL011_BASE + 0x38))
void serial_init(void)
{
    UARTCR = 0;
    UARTIMSC = 0;
    UARTIBRD = 1;
    UARTFBRD = 40;
    UARTLCR_H = (3u << 5) | (1u << 4);
    UARTCR = (1u << 9) | (1u << 8) | 1u;
}
void serial_write_char(char c)
{
    unsigned int spins = 1000000;
    while ((UARTFR & (1u << 5)) && --spins) { }
    if (spins) UARTDR = (uint32_t)c;
}
void serial_write(const char *s)
{
    while (*s) { if (*s == '\n') serial_write_char('\r'); serial_write_char(*s++); }
}
