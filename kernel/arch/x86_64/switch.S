/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

.section .text

/* void context_switch(uint64_t *save_rsp, uint64_t load_rsp)
 *   save_rsp -> rdi, load_rsp -> rsi (SysV argument registers).
 *
 * Cooperative kernel-thread switch. Only the SysV callee-saved registers need
 * preserving across a plain function call, so we push those, stash the current
 * stack pointer into *save_rsp, load the next thread's stack pointer, restore
 * its callee-saved registers, and return onto its saved instruction pointer.
 * Caller-saved registers are already the caller's responsibility. The flags are
 * not saved here; interrupt state is managed by the C driver (schedule() runs
 * with interrupts disabled; threads re-enable them via iretq or the trampoline). */
.global context_switch
.type context_switch, @function
context_switch:
    pushq %rbp
    pushq %rbx
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    movq %rsp, (%rdi)      /* *save_rsp = current rsp */
    movq %rsi, %rsp        /* rsp = next thread's saved rsp */
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbx
    popq %rbp
    ret

/* Entry point a freshly created thread "returns" into on its first switch.
 * thread_create seeds the new stack so that, after context_switch restores the
 * callee-saved registers, r12 holds the entry function and r13 holds its
 * argument, and this label is the return address. Threads run with interrupts
 * enabled, so we sti before entering thread code. If the entry function ever
 * returns, we tear the thread down via thread_exit (which does not return). */
.global thread_trampoline
.type thread_trampoline, @function
thread_trampoline:
    movq %r13, %rdi        /* argument */
    sti                    /* threads are preemptible */
    callq *%r12            /* entry(arg) */
    call thread_exit       /* entry returned: exit (noreturn) */
1:  hlt                    /* defensive: thread_exit never returns */
    jmp 1b
