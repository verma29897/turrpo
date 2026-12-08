/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "timer.h"
#include "irq.h"
#include "serial.h"
#include <stdint.h>

/* 8254 PIT ports. */
#define PIT_CH0_DATA 0x40u
#define PIT_COMMAND  0x43u
/* Channel 0, access lo byte then hi byte, mode 2 (rate generator), binary. */
#define PIT_CH0_MODE2 0x34u

static inline void outb(uint16_t port, uint8_t value)
{
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static void put_dec(uint64_t v)
{
    char buf[21];
    unsigned i = 20;
    buf[20] = '\0';
    if (v == 0) { serial_write("0"); return; }
    while (v) { buf[--i] = (char)('0' + (v % 10)); v /= 10; }
    serial_write(&buf[i]);
}

static void timer_irq_handler(uint8_t irq)
{
    (void)irq;
    timer_record_tick();
    /* Drive any registered per-tick work (the scheduler's preemption hook). The
     * dispatcher has already sent EOI, so a context switch here does not stall
     * further ticks. */
    timer_run_tick_callback();
}

void timer_init(uint32_t hz)
{
    uint32_t actual = 0;
    uint16_t reload = timer_pit_divisor(hz, &actual);

    timer_reset(actual);
    irq_register_handler(IRQ_TIMER, timer_irq_handler);

    /* Program channel 0 as a periodic rate generator. */
    outb(PIT_COMMAND, PIT_CH0_MODE2);
    outb(PIT_CH0_DATA, (uint8_t)(reload & 0xFFu));
    outb(PIT_CH0_DATA, (uint8_t)((reload >> 8) & 0xFFu));

    irq_unmask(IRQ_TIMER);

    serial_write("[TIMER] PIT channel 0 at ");
    put_dec(actual);
    serial_write(" Hz (reload=");
    put_dec(reload == 0u ? 65536u : reload);
    serial_write(")\r\n");
}

void timer_selftest(void)
{
    /* Prove the hardware interrupt actually fires: enable interrupts, wait for
     * the tick counter to advance by a few ticks (periodicity, not a one-shot),
     * then disable interrupts again so the subsequent safe-halt stays clean.
     *
     * The wait is bounded so a dead timer fails loudly instead of hanging; a
     * working PIT crosses the target in tens of milliseconds, far below the
     * spin cap. */
    const uint64_t needed = 3;
    const uint64_t spin_cap = 500000000ULL;

    uint64_t start = timer_ticks();
    uint64_t target = start + needed;

    __asm__ volatile ("sti" ::: "memory");
    uint64_t i = 0;
    while (timer_ticks() < target && i < spin_cap) {
        __asm__ volatile ("pause");
        i++;
    }
    __asm__ volatile ("cli" ::: "memory");

    uint64_t observed = timer_ticks();
    if (observed >= target) {
        serial_write("[TIMER][SELFTEST] PASS: IRQ0 fired, ticks=");
        put_dec(observed);
        serial_write(", uptime_ns=");
        put_dec(timer_uptime_ns());
        serial_write("\r\n");
    } else {
        serial_write("[TIMER][SELFTEST] FAIL: no timer interrupts (ticks=");
        put_dec(observed);
        serial_write(")\r\n");
    }
}
