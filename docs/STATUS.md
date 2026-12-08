# Implementation status

| Feature | Status |
|---|---|
| x86_64 early entry | Implemented; **boot-validated in QEMU** (Limine 11.4.1), higher-half at 0xffffffff80000000 |
| AArch64 early entry | Scaffolded; requires boot validation |
| x86_64 COM1 output | Implemented; **boot-validated** (full boot log on COM1) |
| AArch64 PL011 output | Implemented for QEMU `virt` only |
| x86_64 Limine hybrid BIOS+UEFI ISO script | Implemented; **boot-validated** via `make boot-test` |
| AArch64 Limine UEFI ISO script | Not implemented |
| x86_64 IDT exception gates (0–31) | Implemented; **dispatch confirmed firing at boot** (observed servicing a real #UD before the SSE fix) |
| AArch64 EL1 vector table and ESR/ELR/FAR diagnostics | Implemented; assumes entry at EL1 |
| Limine memory-map and HHDM requests | Implemented; **boot-validated** — parsed a real 16-entry map, HHDM 0xffff800000000000, 2046 MiB usable |
| Physical page allocator (bitmap) | Implemented; single + contiguous alloc/free with reserved/double-free/range guards; host unit tests (41 checks) + **boot self-test PASS**. Note: bitmap is sized to the highest physical address, not highest usable frame (wasteful when a high reserved region exists; see roadmap) |
| Virtual memory manager (x86_64 4-level paging) | Implemented; map/unmap/translate/create/destroy with empty-table reclamation and huge-page-aware translate; host unit tests (33 checks) + **boot self-test PASS**; does not switch CR3 |
| Paging activation (CR3 load) | **Implemented and boot-validated**: `vmm_paging_activate` builds a kernel address space (W^X per section; HHDM 2 MiB-mapped over usable RAM), enables EFER.NXE, and switches CR3; the kernel runs on its own tables and every later self-test passes on them. Huge-page mapping (`vmm_map_2mb`) added with host tests |
| Kernel heap (slab allocator) | Implemented; kmalloc/kzalloc/krealloc/kfree over HHDM-backed frames, size classes 16..2048 + large path, double-free/invalid-pointer guards, diagnostics; host unit tests (28 checks) + **boot self-test PASS** |
| AArch64 paging | Not implemented (x86_64 only for now) |
| x86_64 GDT + TSS | Implemented; own GDT (kernel/user code/data), TSS with RSP0 and IST1; **boot-validated** — CS reloaded to 0x08, TR loaded, #DF routed onto IST1 |
| x86_64 8259 PIC + IRQ dispatch | Implemented; PIC remapped to vectors 32–47, per-line mask/unmask, handler registration, EOI, spurious-IRQ7/15 handling; IRQ path returns via `iretq`; **boot-validated** |
| Periodic timer (x86_64 PIT) | Implemented; PIT channel-0 rate generator, nearest-divisor arithmetic, tick counter and nanosecond uptime; host unit tests (23 checks) + **boot self-test PASS** (IRQ0 observed firing under QEMU) |
| Spinlocks | Implemented; atomic flag via compiler builtins, plus an irqsave/irqrestore variant that disables interrupts while held; exercised by the scheduler self-test |
| Per-CPU data | Scaffolded for the boot CPU (`struct percpu`: current thread, idle, counters); GS-base wiring deferred to SMP |
| Thread model + context switch (x86_64) | Implemented; TCBs, 16 KiB kernel stacks, `context_switch`/trampoline, `thread_create`/`yield`/`exit`; **boot-validated** |
| Preemptive round-robin scheduler | Implemented; FIFO ready queue, time slices, PIT-driven preemption on the boot CPU; host unit tests (125 checks) + **boot self-test PASS** (3 threads, exact spinlock-protected shared count, ~30 preemptions observed under QEMU) |
| APIC / APIC timer, AArch64 GIC + generic timer | Not implemented (PIC+PIT only) |
| SMP / multi-core (AP startup) | Not implemented (boot CPU only; APIC + INIT-SIPI-SIPI are the SMP follow-on) |
| Ring 3 + system calls (x86_64) | Implemented; `int 0x80` ABI (DPL3 gate) with write/getpid/yield/exit, DPL3 user selectors, TSS RSP0 switch, user-pointer range validation; **boot-validated** (a user program runs in ring 3 and its syscalls are serviced) |
| User address space / isolation (x86_64) | Implemented; per-process page tables sharing the kernel's higher half, user pages carry the user bit (kernel stays supervisor-only); **boot-validated** |
| User program loading | Embedded position-independent blob for now; a real ELF loader is a follow-on |
| IPC, fork/exec, multiple processes | Not implemented (user-space follow-on) |
| Block device layer (generic) | Implemented; validated (range/overflow/param-checked) read/write dispatch, per-device stats, named device registry; arch-neutral, runs on both ports; host unit tests (76 checks) + **boot self-test PASS** |
| RAM disk backend | Implemented; memory-backed block device; `ram0` (512-byte sectors × 512 = 256 KiB) registered and exercised at boot; host-tested + **boot self-test PASS** |
| Block cache | Implemented; write-through, fully-associative LRU, single-block granularity over any block device; host-tested + **boot self-test PASS** |
| Filesystem (SimpleFS) | Implemented; a writable block-backed filesystem — superblock, inode table, data-block allocation bitmap, flat namespace, direct blocks; format/mount/create/open/read/write/unlink/list with byte-offset RMW, multi-block files, sparse holes, and persistence across remount; arch-neutral; host unit tests (57 checks) + **boot self-test PASS** (max file 11 KiB; no subdirs/indirect blocks/journaling yet) |
| VFS (mount table + fs dispatch + fd handles) | Implemented; a filesystem-agnostic front end (`vfs_fs_ops`) with a mount table and open-file handles (create/open/read/write/seek/size/close/unlink/list, per-fd position); SimpleFS plugs in via `simplefs_vfs_ops()`; flat namespace resolved at the root mount; host unit tests (55 checks) + **boot self-test PASS**. Hierarchical paths and user-space file syscalls are follow-ons |
| Real storage drivers (AHCI / virtio-blk, PCI) | Not implemented (storage follow-on; needs a PCI layer) |
| Networking — checksum + Ethernet/ARP/IPv4/ICMP/UDP | Implemented; a loopback-driven protocol stack: RFC1071 checksum, Ethernet framing, ARP (request/reply + cache), IPv4 (header build/parse + checksum), ICMP echo, and UDP (with pseudo-header checksum); a software loopback NIC with a receive ring; arch-neutral; host unit tests (42 checks, incl. a known checksum vector and hand-built peer frames) + **boot self-test PASS** (ARP-resolves self, pings self, UDP datagram to self) |
| Hardware NIC driver (virtio-net, PCI) | Not implemented (networking follow-on; needs a PCI/MMIO layer) |
| TCP, sockets, IPv6/NDP, routing | Not implemented (networking follow-on; UDP datagram capture slots stand in for sockets for now) |
| Security model — object capabilities | Implemented; an object-capability engine with no ambient authority: an object registry with per-object rights ceilings and generation-based revocation, per-domain capability spaces with unforgeable (slot+generation) handles, a `cap_check`/`cap_resolve` enforcement boundary, monotonic rights attenuation on derive/delegate (amplification rejected, GRANT required to delegate), and revocation that invalidates every outstanding capability to an object across all domains at once; arch-neutral; host unit tests (89 checks) + **boot self-test PASS** |
| Capability integration (files/devices/memory/IPC, syscall path) | Not implemented (security follow-on; the engine exists, real objects are not yet wired to capabilities and the ring-3 syscalls still use ambient fds) |
| Mandatory access control (labels/domains), resource controls, firewall | Not implemented (security follow-on; layered on top of the capability engine) |
| Audit log, observability, secure update | Not implemented (security follow-on) |
| Cloud runtime — service manager + containers | Implemented; capability-isolated containers (each a protection domain with its own capability space), a guarded lifecycle state machine, a service registry, dependency-ordered startup with cycle detection, restart-policy supervision, and per-container resource quotas (threads/memory/capabilities) charged and enforced; arch-neutral; host unit tests (78 checks) + **boot self-test PASS** |
| Container scheduling, images/rootfs, net namespaces, migration | Not implemented (cloud-runtime follow-on; needs SMP/user-context, real storage, and the firewall) |
| Validation toolkit — PRNG, fault injection, fuzz driver, metrics | Implemented; a deterministic xorshift PRNG, an arm-the-Nth-call fault-injection framework, a property-based fuzz driver that reports the exact iteration an invariant breaks (with a negative-control test proving it catches planted bugs), and metric counters; arch-neutral; host unit tests (27 checks) + **boot self-test PASS** (20,000-op deterministic capability-engine soak, 0 invariant violations) |
| Reproducible build | Verified; `make repro` builds the kernel twice from clean and confirms `kernel.elf` is byte-for-byte identical |
| Load/throughput benchmarks, hardware-compatibility matrix, independent security review | Not done here (validation follow-on; needs a real deployment — intentionally not fabricated in this QEMU-only environment) |
| Production hardening | Not implemented |
