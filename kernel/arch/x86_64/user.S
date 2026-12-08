/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

.section .text
.extern syscall_dispatch

/* ---- int 0x80 entry ----------------------------------------------------- */
/* On entry the CPU has switched to TSS RSP0 and pushed SS,RSP,RFLAGS,CS,RIP.
 * We save the general registers in the exact order syscall_frame expects, hand
 * the frame to the C dispatcher, then restore and return to user mode. rax is
 * restored last so the dispatcher's return value (written into the frame)
 * becomes the user's rax. */
.global syscall_stub
.type syscall_stub, @function
syscall_stub:
    cld
    pushq %rax
    pushq %rbx
    pushq %rcx
    pushq %rdx
    pushq %rbp
    pushq %rsi
    pushq %rdi
    pushq %r8
    pushq %r9
    pushq %r10
    pushq %r11
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15

    movq %rsp, %r12      /* frame base (r12's saved copy is in the frame) */
    movq %r12, %rdi      /* arg: pointer to syscall_frame */
    andq $-16, %rsp
    call syscall_dispatch
    movq %r12, %rsp

    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %r11
    popq %r10
    popq %r9
    popq %r8
    popq %rdi
    popq %rsi
    popq %rbp
    popq %rdx
    popq %rcx
    popq %rbx
    popq %rax
    iretq

/* ---- enter ring 3 ------------------------------------------------------- */
/* void enter_ring3(uint64_t rip, uint64_t rsp): rip -> rdi, rsp -> rsi.
 * Builds an iretq frame with the DPL3 user selectors and drops to user mode with
 * interrupts enabled. Does not return. */
.global enter_ring3
.type enter_ring3, @function
enter_ring3:
    movq $0x23, %rax     /* user data selector (GDT index 4, RPL 3) */
    movw %ax, %ds
    movw %ax, %es
    pushq $0x23          /* SS */
    pushq %rsi           /* RSP */
    pushq $0x202         /* RFLAGS: IF=1, reserved bit */
    pushq $0x1b          /* CS: user code selector (GDT index 3, RPL 3) */
    pushq %rdi           /* RIP */
    iretq

/* ---- kernel save / restore (setjmp/longjmp over the user run) ----------- */
/* int kernel_savepoint(struct kjmp *buf): buf -> rdi. Saves callee-saved regs,
 * the caller's rsp and return address; returns 0 now, 1 when longjmped to. */
.global kernel_savepoint
.type kernel_savepoint, @function
kernel_savepoint:
    movq %rbx, 0(%rdi)
    movq %rbp, 8(%rdi)
    movq %r12, 16(%rdi)
    movq %r13, 24(%rdi)
    movq %r14, 32(%rdi)
    movq %r15, 40(%rdi)
    leaq 8(%rsp), %rax   /* caller's rsp (after the return address is popped) */
    movq %rax, 48(%rdi)
    movq (%rsp), %rax    /* return address */
    movq %rax, 56(%rdi)
    xorl %eax, %eax
    ret

/* void kernel_longjmp(struct kjmp *buf): buf -> rdi. Restores the saved context
 * so kernel_savepoint appears to return 1. Used by SYS_EXIT to leave user mode. */
.global kernel_longjmp
.type kernel_longjmp, @function
kernel_longjmp:
    movq 0(%rdi), %rbx
    movq 8(%rdi), %rbp
    movq 16(%rdi), %r12
    movq 24(%rdi), %r13
    movq 32(%rdi), %r14
    movq 40(%rdi), %r15
    movq 48(%rdi), %rsp
    movl $1, %eax
    jmp *56(%rdi)

/* ---- embedded user program (position-independent) ----------------------- */
/* Runs in ring 3. Writes a message, reads its pid, and exits with pid+41 (so a
 * kernel-side exit code of 42 proves both getpid and exit). RIP-relative data
 * access makes it runnable wherever it is copied. */
.section .rodata
.global user_blob_start
.global user_blob_end
user_blob_start:
    movq $1, %rax               /* SYS_WRITE */
    movq $1, %rdi               /* fd = 1 */
    leaq user_msg(%rip), %rsi
    movq $(user_msg_end - user_msg), %rdx
    int $0x80

    movq $3, %rax               /* SYS_GETPID */
    int $0x80
    addq $41, %rax              /* pid + 41 */
    movq %rax, %rdi             /* exit code */

    movq $2, %rax               /* SYS_EXIT */
    int $0x80
1:  jmp 1b                      /* exit does not return */
user_msg:
    .ascii "Hello from ring 3 (user mode)\n"
user_msg_end:
user_blob_end:
