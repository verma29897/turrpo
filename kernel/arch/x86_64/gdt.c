/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "gdt.h"
#include <stdint.h>

/* One 64-bit TSS. iopb_offset is set past the end of the structure so there is
 * no I/O permission bitmap (all CPL>0 port access would fault, which is what we
 * want). rsp0/ist1 are filled in at init from static kernel-owned stacks. */
struct __attribute__((packed)) tss {
    uint32_t reserved0;
    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist1;
    uint64_t ist2;
    uint64_t ist3;
    uint64_t ist4;
    uint64_t ist5;
    uint64_t ist6;
    uint64_t ist7;
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iopb_offset;
};

/* A standard (code/data) GDT descriptor. */
struct __attribute__((packed)) gdt_desc {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t  base_mid;
    uint8_t  access;
    uint8_t  granularity;
    uint8_t  base_high;
};

/* The 16-byte system (TSS) descriptor occupies two GDT slots. */
struct __attribute__((packed)) gdt_tss_desc {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t  base_mid;
    uint8_t  access;
    uint8_t  granularity;
    uint8_t  base_high;
    uint32_t base_upper;
    uint32_t reserved;
};

struct __attribute__((packed)) gdt_table {
    struct gdt_desc     entries[5]; /* null, kcode, kdata, ucode, udata */
    struct gdt_tss_desc tss;        /* indexes 5 and 6 */
};

struct __attribute__((packed)) gdtr {
    uint16_t limit;
    uint64_t base;
};

/* 16 KiB stacks, 16-byte aligned. One is the privilege-change stack (RSP0),
 * the other backs IST1 for #DF. BSS-resident; no allocator needed this early. */
#define STACK_SIZE 0x4000u
static uint8_t kernel_stack[STACK_SIZE] __attribute__((aligned(16)));
static uint8_t df_stack[STACK_SIZE] __attribute__((aligned(16)));

static struct gdt_table gdt;
static struct tss       tss;

/* access byte: P=1, DPL, S=1(code/data), and the type nibble.
 * granularity byte for long-mode code carries the L (long) bit (0x20). */
static void set_desc(struct gdt_desc *d, uint8_t access, uint8_t gran)
{
    d->limit_low   = 0;
    d->base_low    = 0;
    d->base_mid    = 0;
    d->access      = access;
    d->granularity = gran;   /* limit high nibble = 0 */
    d->base_high   = 0;
}

static void set_tss_desc(struct gdt_tss_desc *d, uint64_t base, uint32_t limit)
{
    d->limit_low  = (uint16_t)(limit & 0xFFFFu);
    d->base_low   = (uint16_t)(base & 0xFFFFu);
    d->base_mid   = (uint8_t)((base >> 16) & 0xFFu);
    d->access     = 0x89u; /* P=1, DPL0, type=0x9 (available 64-bit TSS) */
    d->granularity = (uint8_t)((limit >> 16) & 0x0Fu); /* byte granularity */
    d->base_high  = (uint8_t)((base >> 24) & 0xFFu);
    d->base_upper = (uint32_t)(base >> 32);
    d->reserved   = 0;
}

void gdt_init(void)
{
    /* Null descriptor. */
    set_desc(&gdt.entries[0], 0x00, 0x00);
    /* Kernel code: P, DPL0, S, executable, readable; long-mode (L) bit set. */
    set_desc(&gdt.entries[1], 0x9Au, 0x20u);
    /* Kernel data: P, DPL0, S, writable. */
    set_desc(&gdt.entries[2], 0x92u, 0x00u);
    /* User code (DPL3) and user data (DPL3), for user mode. */
    set_desc(&gdt.entries[3], 0xFAu, 0x20u);
    set_desc(&gdt.entries[4], 0xF2u, 0x00u);

    /* TSS: zero it, then point RSP0 and IST1 at the top of their stacks
     * (x86 stacks grow down, so the usable pointer is the end of the array). */
    uint8_t *p = (uint8_t *)&tss;
    for (unsigned i = 0; i < sizeof(tss); ++i) p[i] = 0;
    tss.rsp0 = (uint64_t)(kernel_stack + STACK_SIZE);
    tss.ist1 = (uint64_t)(df_stack + STACK_SIZE);
    tss.iopb_offset = (uint16_t)sizeof(tss); /* no I/O bitmap */

    set_tss_desc(&gdt.tss, (uint64_t)&tss, (uint32_t)(sizeof(tss) - 1));

    struct gdtr gdtr = { .limit = (uint16_t)(sizeof(gdt) - 1),
                         .base  = (uint64_t)&gdt };

    /* Load the GDT, then reload CS via a far return (long mode has no far jmp
     * to an immediate), then reload the data segment registers. */
    __asm__ volatile (
        "lgdt %0\n\t"
        "pushq %1\n\t"            /* new CS */
        "leaq 1f(%%rip), %%rax\n\t"
        "pushq %%rax\n\t"
        "lretq\n\t"
        "1:\n\t"
        "mov %2, %%ax\n\t"
        "mov %%ax, %%ds\n\t"
        "mov %%ax, %%es\n\t"
        "mov %%ax, %%ss\n\t"
        "mov %%ax, %%fs\n\t"
        "mov %%ax, %%gs\n\t"
        :
        : "m"(gdtr), "i"((uint64_t)GDT_KERNEL_CODE), "i"((uint16_t)GDT_KERNEL_DATA)
        : "rax", "memory");

    /* Load the task register with the TSS selector. */
    __asm__ volatile ("ltr %0" : : "r"((uint16_t)GDT_TSS) : "memory");
}

void tss_set_rsp0(uint64_t rsp0)
{
    tss.rsp0 = rsp0;
}
