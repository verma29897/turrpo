/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#ifndef TURRPO_SYSCALL_H
#define TURRPO_SYSCALL_H

#include <stdint.h>

/* Call numbers (kept small and stable). */
#define SYS_WRITE  1 /* (fd, user_buf, len) -> bytes written */
#define SYS_EXIT   2 /* (code) -> does not return to the caller */
#define SYS_GETPID 3 /* () -> current pid */
#define SYS_YIELD  4 /* () -> 0 (reschedule) */

/* Saved register frame built by syscall_stub (order matches its pushes). */
struct syscall_frame {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rdi, rsi, rbp, rdx, rcx, rbx, rax;
};

/* Install the int 0x80 IDT gate (DPL3). Call after the IDT exists. */
void syscall_init(void);

/* C half of the trap, called from syscall_stub with a pointer to the frame. */
void syscall_dispatch(struct syscall_frame *f);

/* Boot self-test: build a user address space, load the embedded program, enter
 * ring 3, service its syscalls, and verify it ran and exited cleanly. Prints
 * [USERMODE][SELFTEST] PASS or FAIL. Leaves the kernel address space active. */
void usermode_selftest(void);

#endif /* TURRPO_SYSCALL_H */
