/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

.section .text.entry, "ax"
.global _start
.type _start, %function
_start:
    msr daifset, #0xf
    adrp x9, boot_stack_top
    add x9, x9, :lo12:boot_stack_top
    mov sp, x9
    bl kernel_main
1:  wfi
    b 1b
.size _start, .-_start

.section .bss.stack, "aw", %nobits
.balign 16
boot_stack_bottom:
    .skip 65536
boot_stack_top:
