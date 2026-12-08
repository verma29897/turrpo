/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

.section .text.vectors, "ax"
.balign 2048
.global aarch64_vector_table
.type aarch64_vector_table, %function
aarch64_vector_table:
    .rept 16
        b aarch64_exception_entry
        .space 124
    .endr
.size aarch64_vector_table, .-aarch64_vector_table

.section .text
.extern aarch64_exception_dispatch
.type aarch64_exception_entry, %function
aarch64_exception_entry:
    msr daifset, #0xf
    bl aarch64_exception_dispatch
1:  wfi
    b 1b
