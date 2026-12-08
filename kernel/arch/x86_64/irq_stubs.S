/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

.section .text
.extern x86_64_irq_dispatch

/* One entry stub per legacy IRQ line. IRQ n enters on vector 32+n. We push a
 * dummy error code (0) so the saved-register frame is byte-identical to the
 * exception path (isr_stubs.S), then the vector, then jump to the common
 * trampoline. Unlike an exception, an IRQ returns: the trampoline restores all
 * registers and executes iretq. */
.macro IRQ_STUB n, vec
.global irq_stub_\n
.type irq_stub_\n, @function
irq_stub_\n:
    pushq $0
    pushq $\vec
    jmp irq_common
.endm

IRQ_STUB 0,  32
IRQ_STUB 1,  33
IRQ_STUB 2,  34
IRQ_STUB 3,  35
IRQ_STUB 4,  36
IRQ_STUB 5,  37
IRQ_STUB 6,  38
IRQ_STUB 7,  39
IRQ_STUB 8,  40
IRQ_STUB 9,  41
IRQ_STUB 10, 42
IRQ_STUB 11, 43
IRQ_STUB 12, 44
IRQ_STUB 13, 45
IRQ_STUB 14, 46
IRQ_STUB 15, 47

.type irq_common, @function
irq_common:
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

    /* 15 GPRs saved (120 bytes). The vector sits just above them; the dummy
     * error code is above that (unused for IRQs). */
    movq %rsp, %r12
    movq 120(%r12), %rdi      /* vector -> first argument */
    andq $-16, %rsp           /* 16-byte align for the call */
    call x86_64_irq_dispatch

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
    addq $16, %rsp            /* discard vector + dummy error code */
    iretq
