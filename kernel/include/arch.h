/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#ifndef TURRPO_ARCH_H
#define TURRPO_ARCH_H
void arch_early_init(void);
__attribute__((noreturn)) void arch_halt_forever(void);
const char *arch_name(void);
#endif
