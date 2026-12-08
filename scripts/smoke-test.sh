#!/usr/bin/env bash
# Copyright (C) 2026 Turrpo (turrpo.com)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ARCH="${ARCH:-x86_64}"
ELF="$ROOT/build/$ARCH/kernel.elf"
command -v readelf >/dev/null || { echo "readelf is required" >&2; exit 1; }
[[ -s "$ELF" ]] || { echo "Missing kernel ELF: $ELF" >&2; exit 1; }

# Capture nm/readelf output once and match it with here-strings. Piping nm into
# `grep -q` is unsafe here: grep closes the pipe on the first match, nm takes a
# SIGPIPE, and `set -o pipefail` then reports the pipeline as failed even though
# the symbol was found -- an intermittent false "Missing symbol".
HDR="$(readelf -h "$ELF")"
SYMS="$(nm "$ELF")"
has() { grep -Eq "$1" <<<"$SYMS"; }        # regex over the symbol table
hashdr() { grep -q "$1" <<<"$HDR"; }

hashdr 'ELF64' || { echo "Expected ELF64 kernel" >&2; exit 1; }
hashdr 'EXEC' || { echo "Expected executable ELF" >&2; exit 1; }
echo "PASS: $ARCH ELF format and executable type"

if [[ "$ARCH" == x86_64 ]]; then
  has ' _start$' || { echo "Missing _start symbol" >&2; exit 1; }
  has ' kernel_main$' || { echo "Missing kernel_main symbol" >&2; exit 1; }
  has ' exception_init$' || { echo "Missing exception_init symbol" >&2; exit 1; }
  for vector in $(seq 0 31); do
    has " isr${vector}$" || { echo "Missing ISR vector ${vector}" >&2; exit 1; }
  done
fi
echo "PASS: required entry symbols"

# physical memory manager symbols must be linked in (arch-independent).
for sym in mm_init pmm_init pmm_alloc_page pmm_free_page pmm_alloc_pages pmm_free_pages; do
  has " ${sym}$" || { echo "Missing symbol ${sym}" >&2; exit 1; }
done
echo "PASS: memory-manager symbols"

# heap: kernel slab allocator symbols (arch-independent).
for sym in heap_init heap_create heap_alloc heap_free kmalloc kzalloc krealloc kfree; do
  has " ${sym}$" || { echo "Missing heap symbol ${sym}" >&2; exit 1; }
done
echo "PASS: heap-allocator symbols"

# virtual memory manager symbols (x86_64 paging).
if [[ "$ARCH" == x86_64 ]]; then
  for sym in vmm_init vmm_create vmm_map vmm_map_2mb vmm_unmap vmm_translate vmm_destroy vmm_activate vmm_paging_activate; do
    has " ${sym}$" || { echo "Missing symbol ${sym}" >&2; exit 1; }
  done
  echo "PASS: virtual-memory symbols (incl. paging activation)"
fi

# interrupt and timer management.
# timer_* accounting is arch-independent; the controllers are x86_64.
for sym in timer_init timer_selftest timer_record_tick timer_ticks timer_uptime_ns timer_pit_divisor; do
  has " ${sym}$" || { echo "Missing timer symbol ${sym}" >&2; exit 1; }
done
echo "PASS: timer symbols"
if [[ "$ARCH" == x86_64 ]]; then
  for sym in gdt_init irq_init irq_register_handler irq_unmask x86_64_irq_dispatch; do
    has " ${sym}$" || { echo "Missing symbol ${sym}" >&2; exit 1; }
  done
  for vector in $(seq 0 15); do
    has " irq_stub_${vector}$" || { echo "Missing IRQ stub ${vector}" >&2; exit 1; }
  done
  echo "PASS: GDT/IRQ symbols"
fi

# scheduler. Policy (ready queue, slices) is arch-independent; the driver and
# context switch are x86_64.
for sym in sched_rq_push sched_rq_pop sched_account_tick sched_alloc_tid; do
  has " ${sym}$" || { echo "Missing scheduler-policy symbol ${sym}" >&2; exit 1; }
done
echo "PASS: scheduler-policy symbols"
if [[ "$ARCH" == x86_64 ]]; then
  for sym in sched_init thread_create thread_yield thread_exit context_switch thread_trampoline; do
    has " ${sym}$" || { echo "Missing symbol ${sym}" >&2; exit 1; }
  done
  echo "PASS: thread/context-switch symbols"
fi

# user space and system calls (x86_64).
if [[ "$ARCH" == x86_64 ]]; then
  for sym in syscall_init syscall_dispatch syscall_stub enter_ring3 kernel_savepoint kernel_longjmp usermode_selftest vmm_create_user_space tss_set_rsp0; do
    has " ${sym}$" || { echo "Missing symbol ${sym}" >&2; exit 1; }
  done
  has " user_blob_start$" || { echo "Missing user program blob" >&2; exit 1; }
  echo "PASS: user-space/syscall symbols"
fi

# block storage layer (device I/O + registry + RAM disk + cache).
# All arch-independent; linked into both ports.
for sym in block_init block_selftest block_read block_write block_register block_find \
           ramdisk_init block_cache_init block_cache_read block_cache_write; do
  has " ${sym}$" || { echo "Missing block symbol ${sym}" >&2; exit 1; }
done
echo "PASS: block-storage symbols"

# SimpleFS filesystem over the block layer (arch-independent).
for sym in simplefs_format simplefs_mount simplefs_create simplefs_open simplefs_read \
           simplefs_write simplefs_unlink simplefs_list simplefs_vfs_ops simplefs_selftest; do
  has " ${sym}$" || { echo "Missing SimpleFS symbol ${sym}" >&2; exit 1; }
done
echo "PASS: SimpleFS symbols"

# VFS layer (mount table + fd handles; arch-independent).
for sym in vfs_mount vfs_unmount vfs_create vfs_open vfs_read vfs_write vfs_seek \
           vfs_close vfs_unlink vfs_list vfs_selftest; do
  has " ${sym}$" || { echo "Missing VFS symbol ${sym}" >&2; exit 1; }
done
echo "PASS: VFS symbols"

# networking stack (checksum + Ethernet/ARP/IPv4/ICMP/UDP; arch-independent).
for sym in net_checksum netif_loopback_init netif_poll net_rx arp_request arp_resolve \
           net_send_udp net_send_ping net_selftest; do
  has " ${sym}$" || { echo "Missing net symbol ${sym}" >&2; exit 1; }
done
echo "PASS: networking symbols"

# capability system (object-capability engine; arch-independent).
for sym in cap_registry_init cap_object_create cap_object_revoke cap_object_destroy \
           cap_space_init cap_install cap_check cap_resolve cap_derive cap_delegate \
           cap_revoke cap_delete cap_init cap_selftest; do
  has " ${sym}$" || { echo "Missing capability symbol ${sym}" >&2; exit 1; }
done
echo "PASS: capability-system symbols"

# container / service manager (capability-isolated containers; arch-independent).
for sym in svc_init svc_create svc_start svc_stop svc_fail svc_destroy svc_start_all \
           svc_supervise res_charge res_release container_install_cap container_init container_selftest; do
  has " ${sym}$" || { echo "Missing container symbol ${sym}" >&2; exit 1; }
done
echo "PASS: container/service-manager symbols"

# validation toolkit (PRNG + fault injection + fuzz driver; arch-independent).
for sym in rng_seed rng_next fault_arm fault_should_fail fuzz_run metric_register \
           validate_init validate_selftest; do
  has " ${sym}$" || { echo "Missing validation symbol ${sym}" >&2; exit 1; }
done
echo "PASS: validation-toolkit symbols"
