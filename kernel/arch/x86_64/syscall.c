/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "syscall.h"
#include "exceptions.h"
#include "gdt.h"
#include "vmm.h"
#include "pmm.h"
#include "heap.h"
#include "mm.h"
#include "sched.h"
#include "serial.h"
#include <stdint.h>

/* From user.S. */
extern void syscall_stub(void);
__attribute__((noreturn)) extern void enter_ring3(uint64_t rip, uint64_t rsp);
extern char user_blob_start[];
extern char user_blob_end[];

/* setjmp/longjmp-style save of the kernel context across the user run. Layout
 * must match the offsets used in user.S. */
struct kjmp {
    uint64_t rbx, rbp, r12, r13, r14, r15, rsp, rip;
};
extern int  kernel_savepoint(struct kjmp *buf);
__attribute__((noreturn)) extern void kernel_longjmp(struct kjmp *buf);

#define SYSCALL_VECTOR 0x80u

/* Everything below this virtual address is user space; the kernel/HHDM live
 * above it. User pointers passed to syscalls must stay below it. */
#define USER_ADDR_LIMIT 0x0000800000000000ULL

/* Fixed layout for the single embedded program. */
#define USER_CODE_VA  0x0000000000400000ULL /* 4 MiB */
#define USER_STACK_VA 0x0000000000500000ULL /* 5 MiB, one page */
#define USER_KSTACK_SIZE 0x4000u

static struct addr_space user_as;
static struct kjmp kernel_ctx;

static uint64_t g_user_pid;
static volatile uint64_t g_exit_code;
static volatile int g_user_exited;
static volatile uint64_t g_write_bytes;

static void put_dec(uint64_t v)
{
    char buf[21];
    unsigned i = 20;
    buf[20] = '\0';
    if (v == 0) { serial_write("0"); return; }
    while (v) { buf[--i] = (char)('0' + (v % 10)); v /= 10; }
    serial_write(&buf[i]);
}

void syscall_init(void)
{
    /* DPL3 so ring-3 code may `int 0x80`. */
    idt_set_gate(SYSCALL_VECTOR, (void *)syscall_stub, 0u, 3u);
    serial_write("[SYSCALL] int 0x80 gate installed (DPL3)\r\n");
}

/* Copy a user buffer to the serial console. The pointer is validated to lie in
 * user space so a program cannot have the kernel read its own memory. The page
 * mapping itself is trusted here (single embedded program); walking the user
 * tables to confirm each page is a hardening step for untrusted programs. */
static uint64_t sys_write(uint64_t fd, uint64_t buf, uint64_t len)
{
    if (fd != 1)
        return (uint64_t)-1;
    if (len == 0)
        return 0;
    if (buf >= USER_ADDR_LIMIT || len > USER_ADDR_LIMIT ||
        buf + len > USER_ADDR_LIMIT || buf + len < buf)
        return (uint64_t)-1;

    const char *p = (const char *)(uintptr_t)buf;
    for (uint64_t i = 0; i < len; ++i)
        serial_write_char(p[i]);
    g_write_bytes += len;
    return len;
}

__attribute__((noreturn)) static void sys_exit(uint64_t code)
{
    g_exit_code = code;
    g_user_exited = 1;
    /* Return to the kernel address space before leaving user context. */
    struct addr_space kspace = { .root_phys = vmm_kernel_root() };
    vmm_activate(&kspace);
    kernel_longjmp(&kernel_ctx);
}

void syscall_dispatch(struct syscall_frame *f)
{
    uint64_t num = f->rax;
    uint64_t ret = (uint64_t)-1;
    switch (num) {
    case SYS_WRITE:
        ret = sys_write(f->rdi, f->rsi, f->rdx);
        break;
    case SYS_GETPID:
        ret = g_user_pid;
        break;
    case SYS_YIELD:
        thread_yield();
        ret = 0;
        break;
    case SYS_EXIT:
        sys_exit(f->rdi); /* does not return */
        break;
    default:
        ret = (uint64_t)-1;
        break;
    }
    f->rax = ret;
}

static void restore_kernel_segments(void)
{
    __asm__ volatile (
        "mov $0x10, %%ax\n\t"
        "mov %%ax, %%ds\n\t"
        "mov %%ax, %%es\n\t"
        "mov %%ax, %%ss\n\t"
        ::: "rax", "memory");
}

void usermode_selftest(void)
{
    struct pmm *pmm = mm_pmm();
    uint64_t hhdm = mm_hhdm();
    uint64_t blob_len = (uint64_t)(user_blob_end - user_blob_start);

    serial_write("[USERMODE] preparing ring 3 program (");
    put_dec(blob_len);
    serial_write(" bytes)\r\n");

    if (blob_len == 0 || blob_len > PMM_PAGE_SIZE) {
        serial_write("[USERMODE][SELFTEST] FAIL: blob size\r\n");
        return;
    }

    if (vmm_create_user_space(&user_as, pmm, hhdm) != VMM_OK) {
        serial_write("[USERMODE][SELFTEST] FAIL: create user space\r\n");
        return;
    }

    /* User code page: copy the position-independent blob in, map it read-only
     * executable to the user. */
    uint64_t code_phys = pmm_alloc_page(pmm);
    uint64_t stack_phys = pmm_alloc_page(pmm);
    if (code_phys == PMM_NULL || stack_phys == PMM_NULL) {
        serial_write("[USERMODE][SELFTEST] FAIL: out of frames\r\n");
        return;
    }
    char *code_dst = (char *)(uintptr_t)(code_phys + hhdm);
    for (uint64_t i = 0; i < blob_len; ++i)
        code_dst[i] = user_blob_start[i];

    if (vmm_map(&user_as, USER_CODE_VA, code_phys, VMM_USER | VMM_EXEC, pmm, hhdm)
            != VMM_OK ||
        vmm_map(&user_as, USER_STACK_VA, stack_phys, VMM_USER | VMM_WRITE, pmm, hhdm)
            != VMM_OK) {
        serial_write("[USERMODE][SELFTEST] FAIL: map user pages\r\n");
        return;
    }

    /* Kernel stack for this user context's ring3->ring0 traps, distinct from the
     * stack usermode_selftest runs on. HHDM-backed, so it is reachable in the
     * user address space too (the higher half is shared). */
    uint8_t *kstk = kmalloc(USER_KSTACK_SIZE);
    if (!kstk) {
        serial_write("[USERMODE][SELFTEST] FAIL: kernel stack\r\n");
        return;
    }
    tss_set_rsp0((uint64_t)(kstk + USER_KSTACK_SIZE));

    g_user_pid = 1;
    g_exit_code = 0;
    g_user_exited = 0;
    g_write_bytes = 0;

    uint64_t user_rsp = USER_STACK_VA + PMM_PAGE_SIZE; /* top, 16-aligned */

    serial_write("[USERMODE] entering ring 3 (user code at 0x400000)\r\n");

    if (kernel_savepoint(&kernel_ctx) == 0) {
        /* Switch to the user address space and drop to ring 3. Control returns
         * to just after the savepoint via SYS_EXIT's longjmp. */
        vmm_activate(&user_as);
        enter_ring3(USER_CODE_VA, user_rsp);
    }

    /* Back in the kernel: CR3 was restored by sys_exit; fix up the data segments
     * that enter_ring3 loaded with user selectors. */
    restore_kernel_segments();

    int ok = 1;
    if (!g_user_exited) ok = 0;            /* SYS_EXIT reached the kernel */
    if (g_exit_code != 42) ok = 0;         /* getpid()==1 -> exit(1+41) */
    if (g_write_bytes == 0) ok = 0;        /* SYS_WRITE serviced */

    if (ok) {
        serial_write("[USERMODE][SELFTEST] PASS: ring3 ran, wrote ");
        put_dec(g_write_bytes);
        serial_write(" bytes, getpid=");
        put_dec(g_user_pid);
        serial_write(", exit=");
        put_dec(g_exit_code);
        serial_write("\r\n");
    } else {
        serial_write("[USERMODE][SELFTEST] FAIL: exited=");
        put_dec(g_user_exited);
        serial_write(" exit=");
        put_dec(g_exit_code);
        serial_write(" wrote=");
        put_dec(g_write_bytes);
        serial_write("\r\n");
    }
}
