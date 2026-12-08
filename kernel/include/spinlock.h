/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#ifndef TURRPO_SPINLOCK_H
#define TURRPO_SPINLOCK_H

#include <stdint.h>

typedef struct spinlock {
    volatile int locked;
} spinlock_t;

#define SPINLOCK_INIT { 0 }

static inline void spinlock_init(spinlock_t *l) { l->locked = 0; }

static inline void spin_lock(spinlock_t *l)
{
    while (__atomic_test_and_set(&l->locked, __ATOMIC_ACQUIRE))
        __asm__ volatile ("pause");
}

static inline void spin_unlock(spinlock_t *l)
{
    __atomic_clear(&l->locked, __ATOMIC_RELEASE);
}

#if defined(__x86_64__)
/* Save the interrupt flag and disable interrupts, then take the lock. The saved
 * RFLAGS is returned through `flags` and must be passed back to the unlock. */
static inline void spin_lock_irqsave(spinlock_t *l, uint64_t *flags)
{
    uint64_t f;
    __asm__ volatile ("pushfq; popq %0; cli" : "=r"(f) :: "memory");
    while (__atomic_test_and_set(&l->locked, __ATOMIC_ACQUIRE))
        __asm__ volatile ("pause");
    *flags = f;
}

static inline void spin_unlock_irqrestore(spinlock_t *l, uint64_t flags)
{
    __atomic_clear(&l->locked, __ATOMIC_RELEASE);
    __asm__ volatile ("pushq %0; popfq" :: "r"(flags) : "memory", "cc");
}
#else
/* Portable fallback for builds without the x86 interrupt-flag intrinsics. */
static inline void spin_lock_irqsave(spinlock_t *l, uint64_t *flags)
{
    *flags = 0;
    spin_lock(l);
}
static inline void spin_unlock_irqrestore(spinlock_t *l, uint64_t flags)
{
    (void)flags;
    spin_unlock(l);
}
#endif

#endif /* TURRPO_SPINLOCK_H */
