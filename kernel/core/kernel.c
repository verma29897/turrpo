/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "arch.h"
#include "serial.h"
#include "mm.h"
#include "block.h"
#include "simplefs.h"
#include "vfs.h"
#include "net.h"
#include "cap.h"
#include "container.h"
#include "validate.h"

/* Timer bring-up is architecture-specific (x86_64 PIT) and is feature-gated so
 * the aarch64 build, which has no PIT driver yet, still links. */
#if defined(__x86_64__)
#include "timer.h"
#include "sched.h"
#include "syscall.h"
#endif

#define TIMER_HZ 100u

void kernel_main(void)
{
    serial_init();
    serial_write("\r\n========================================\r\n");
    serial_write("              TURRPO OS                 \r\n");
    serial_write("       Independent Server Kernel       \r\n");
    serial_write("========================================\r\n");
    serial_write("[BOOT] Entry point reached\r\n");
    serial_write("[ARCH] ");
    serial_write(arch_name());
    serial_write("\r\n");
    arch_early_init();
    serial_write("[KERN] Early initialization complete\r\n");
    mm_init();
    /* Storage: the block layer is architecture-neutral (it rests on the heap),
     * so it runs on both ports. SimpleFS then formats/mounts the RAM disk. */
    block_init();
    simplefs_selftest();
    vfs_selftest();
    /* Networking: a loopback-driven Ethernet/ARP/IPv4/ICMP/UDP stack. */
    net_selftest();
    /* Security: the object-capability engine (no ambient authority). Arch-neutral
     * like the storage and networking cores, so it runs on both ports. */
    cap_init();
    /* Cloud runtime: a service manager over capability-isolated containers with
     * resource quotas and supervised lifecycles. Builds on the capability engine. */
    container_init();
    /* Production validation: deterministic fuzz soak of the capability engine and
     * a fault-injection self-check. */
    validate_init();
#if defined(__x86_64__)
    timer_init(TIMER_HZ);
    timer_selftest();
    sched_init();
    sched_selftest();
    usermode_selftest();
#endif
    serial_write("[INFO] Experimental build; not production-ready\r\n");
    serial_write("TURRPO: HALTING SAFELY\r\n");
    arch_halt_forever();
}
