# TURRPO OS roadmap

This is a subsystem overview of the kernel: what is implemented and what is
planned, in roughly boot order. Implementation status per feature is in
`docs/STATUS.md`.

## Boot and early diagnostics

Implemented: x86_64 and AArch64 assembly entry, per-architecture linker scripts,
an early serial console (COM1 on x86_64, PL011 on the QEMU `virt` machine),
architecture identity and a safe halt, cross-build and ELF smoke-test scripts,
and x86_64 Limine BIOS+UEFI ISO packaging.

## CPU exceptions

Implemented: an x86_64 IDT with exception gates for vectors 0–31 and normalized
error-code stubs; an AArch64 `CurrentEL` check and `VBAR_EL1` vector table for
EL1; serial panic diagnostics (vector and error code on x86_64, ESR/ELR/FAR on
AArch64).

## Boot protocol and memory map

Implemented: Limine memory-map and HHDM requests with base-revision validation;
memory-map parsing and reserved-region handling (only fully contained usable
frames are freed); a bitmap physical page allocator with single and contiguous
alloc/free and next-fit single allocation; the invariant
`free + used + reserved == total` with double-free, reserved-frame, alignment and
range guards; host unit tests and a boot-time self-test over live firmware
memory.

Planned: size the bitmap to the highest usable frame rather than the highest
physical address.

## Virtual memory and allocators

Implemented: x86_64 four-level page-table operations
(create/map/map_range/unmap/translate/destroy) plus 2 MiB huge-page mapping;
on-demand intermediate-table allocation, empty-table reclamation on unmap, and
huge-page-aware translate; guard pages (unmapped gaps report absent). Paging is
activated: `vmm_paging_activate` builds a kernel address space (kernel image
mapped W^X per section, HHDM reconstructed over usable RAM with 2 MiB pages),
enables `EFER.NXE`, and switches CR3, so the kernel runs on its own tables. A
slab heap provides `kmalloc`/`kzalloc`/`krealloc`/`kfree` over HHDM-backed frames
(size classes 16..2048 plus a large path) with double-free and invalid-pointer
detection.

Planned: empty-slab reclamation back to the allocator, a buddy allocator for
large/variable blocks, and AArch64 page-table operations.

## Interrupts and timer

Implemented: an x86_64 GDT with kernel/user code and data selectors and a TSS
carrying RSP0 and an IST1 stack (`#DF` routed onto IST1); the 8259 PIC remapped
to vectors 32–47 with per-line mask/unmask, handler registration, end-of-interrupt
and spurious-IRQ handling; IRQ entry stubs and a returning dispatch path; the
8254 PIT channel-0 periodic timer with nearest-divisor arithmetic, a tick counter
and nanosecond uptime; host unit tests and a boot self-test that confirms IRQ0
fires.

Planned: the local APIC and APIC timer, the AArch64 GIC and generic timer.

## Scheduler

Implemented: spinlocks (an atomic flag plus an interrupt-disabling irqsave
variant); per-CPU data scaffolding for the boot CPU; a thread model with thread
control blocks, kernel stacks, `context_switch` and a trampoline, and
`thread_create`/`thread_yield`/`thread_exit`; a preemptive round-robin scheduler
(FIFO ready queue, time slices, PIT-driven preemption) with host unit tests and a
boot self-test.

Planned: SMP — local-APIC and INIT-SIPI-SIPI application-processor startup, the
AArch64 GIC and generic timer, per-CPU areas via the GS base and the scheduler
running on every core, context switching into user address spaces, and a reaper
to reclaim exited threads' stacks (currently leaked by design).

## User space and system calls

Implemented: per-process user address spaces (sharing the kernel's higher half,
user pages carrying the user bit); ring-3 entry via `iretq` with DPL3 selectors
and a TSS RSP0 kernel stack on traps; an `int 0x80` system-call ABI
(write/getpid/yield/exit) with user-pointer range validation and a saved-context
return path; a single embedded user program exercised by a boot self-test.

Planned: a real ELF loader, multiple processes, fork/exec, IPC and an init
process, a `syscall`/`sysret` fast path, and recoverable page-fault / `#GP`
handling.

## Storage and filesystem

Implemented: a generic block-device layer with validated (range/overflow/param
checked) read/write dispatch, per-device statistics and a named device registry;
a RAM disk backend (`ram0`, 512-byte sectors × 512 = 256 KiB); a write-through,
fully-associative LRU block cache. On top of it, SimpleFS — a writable
block-backed filesystem (superblock, inode table, data-block allocation bitmap,
flat namespace, direct blocks) with format/mount/create/open/read/write/unlink/
list, byte-offset read-modify-write, multi-block files, sparse holes and
persistence across remount. A filesystem-agnostic VFS provides a mount table and
open-file handles (`vfs_fs_ops`, a per-fd position) that SimpleFS plugs into. All
arch-neutral, with host unit tests and boot self-tests.

Planned: hierarchical paths and multiple mounts; user-space file system calls;
subdirectories, indirect blocks and crash-consistency; real storage drivers
(virtio-blk, then AHCI/SATA and NVMe), which first need a PCI enumeration layer
and MMIO mappings; running SimpleFS over the block cache with multi-block
entries, read-ahead and a writeback mode.

## Networking

Implemented: an RFC1071 one's-complement checksum; Ethernet framing with
unicast/broadcast filtering; ARP (request/reply with a cache; answers for its own
address, learns senders); IPv4 (header build/parse with checksum, delivery only
for frames addressed to the interface); ICMP echo; UDP (pseudo-header checksum,
received datagrams captured by source and ports). A software loopback NIC and a
poll loop drive the whole stack without hardware. Arch-neutral, with host unit
tests (including a known checksum vector and hand-built peer frames) and a boot
self-test.

Planned: a real hardware NIC (a virtio-net driver and the PCI/MMIO layer it
needs); TCP (connections, retransmit, flow/congestion control) and a real socket
API; IPv6 and NDP, routing beyond a single on-link interface, and DHCP/DNS
clients.

## Security

The design goal is a system that is secure by construction rather than a hardened
copy of the Unix model. Mainstream Unix security rests on ambient authority — a
process acts with the full power of its uid and the kernel checks an object's mode
bits at use time — which is the root of privilege escalation and confused-deputy
attacks. The kernel uses an object-capability model instead.

Implemented: an object registry naming the kernel objects capabilities can refer
to (type, identity, opaque pointer, and a rights ceiling no capability may
exceed), with a monotonic per-object generation used for revocation; per-domain
capability spaces whose handles encode a slot index plus a per-slot generation,
so a fabricated or stale handle names no live capability and a handle is
meaningless outside the space that minted it; an enforcement boundary
(`cap_check`/`cap_resolve`) through which a domain obtains an object only via a
held capability carrying the required rights; monotonic rights attenuation on
derive and delegate (amplification rejected, an explicit GRANT right required to
delegate); and revocation that invalidates every outstanding capability to an
object across all domains at once. Arch-neutral, with host unit tests and a boot
self-test exercising each property.

Planned: wire real objects (files/VFS handles, block devices, memory regions and
IPC endpoints) to capabilities and make the ring-3 syscall path present a
capability instead of an ambient descriptor; a mandatory-access-control / label
layer on top of capabilities; resource controls and a network firewall; an audit
log and observability of security decisions; and a secure-update design.

## Cloud runtime and containers

A container here is the natural unit of a capability OS, not namespaces and
cgroups bolted onto ambient authority: a protection domain (its own capability
space, so it touches only what it was granted — isolation by construction) with a
resource quota and a supervised lifecycle.

Implemented: containers as capability-isolated domains (each embeds a capability
space over a shared object registry, so a capability granted to one container is
meaningless in another); a lifecycle state machine (created → running →
stopped/failed) with guarded transitions and a service registry; dependency-
ordered startup that reports an unsatisfiable graph (missing dependency or a
cycle) rather than looping; supervision with a restart policy (never / on-failure
/ always); and per-container resource quotas for threads, memory and capabilities,
charged on use and denied when exceeded. Arch-neutral, with host unit tests and a
boot self-test.

Planned: scheduling a container's threads onto CPUs with address-space switching;
image and rootfs management on real storage; network namespaces wired to the
firewall and per-container virtual interfaces; live migration and
checkpoint/restore.

## Validation and reproducibility

This area is about proving robustness. In a freestanding kernel under QEMU there
is no production workload, load generator or hardware fleet, so real
throughput/latency benchmarks and a hardware-compatibility matrix cannot be
produced here and are not fabricated; what is buildable is the validation
infrastructure that production hardening rests on.

Implemented: a deterministic PRNG, so every randomized run reproduces from its
seed; a fault-injection framework that arms a point to fail the Nth call for a
window; a property-based fuzz driver that evaluates an invariant after every step
and reports the exact iteration it first breaks (a negative-control test plants a
violation to prove the driver catches it); metric counters; a boot self-test that
soak-tests the live capability engine with 20,000 randomized operations
deterministically (0 invariant violations, with a run fingerprint); and a
reproducible-build check (`make repro`) that confirms `kernel.elf` is byte-for-byte
identical across two clean builds.

Planned (needs a real deployment): throughput/latency load testing with
p50/p95/p99 and guardrails on real or staging hardware; long-duration soak and
fault injection against the full running system; a hardware-compatibility matrix
and an independent security review; and CI wiring of the fuzz, reproducible-build
and boot self-tests as gates.
