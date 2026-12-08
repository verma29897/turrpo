/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

.section .text.entry, "ax"
.global _start
.type _start, @function
.extern kernel_main
_start:
    cli
    lea boot_stack_top(%rip), %rsp
    andq $-16, %rsp
    xorq %rbp, %rbp
    call kernel_main
1:  cli
    hlt
    jmp 1b
.size _start, .-_start

.section .bss.stack, "aw", @nobits
.balign 16
boot_stack_bottom:
    .skip 65536
boot_stack_top:
