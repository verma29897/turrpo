#!/usr/bin/env bash
# Copyright (C) 2026 Turrpo (turrpo.com)
# Host unit tests for architecture-neutral kernel logic. These compile the same
# source used by the kernel with the host compiler and run it natively; they do
# not require a cross toolchain, a bootloader, or QEMU.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
HOSTCC="${HOSTCC:-cc}"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

CFLAGS=(-std=c11 -O2 -Wall -Wextra -Werror -I"$ROOT/kernel/include")

echo "== pmm unit tests =="
"$HOSTCC" "${CFLAGS[@]}" \
    "$ROOT/kernel/core/pmm.c" \
    "$ROOT/tests/test_pmm.c" \
    -o "$WORK/test_pmm"
"$WORK/test_pmm"

echo
echo "== vmm unit tests (x86_64 paging) =="
# -DVMM_HOST_TEST compiles out the privileged CR3/INVLPG paths so the walk logic
# runs natively over simulated RAM.
"$HOSTCC" "${CFLAGS[@]}" -DVMM_HOST_TEST \
    "$ROOT/kernel/core/pmm.c" \
    "$ROOT/kernel/arch/x86_64/vmm.c" \
    "$ROOT/tests/test_vmm.c" \
    -o "$WORK/test_vmm"
"$WORK/test_vmm"

echo
echo "== heap unit tests (kernel slab allocator) =="
# -DHEAP_HOST_TEST excludes heap_init and its serial self-test.
"$HOSTCC" "${CFLAGS[@]}" -DHEAP_HOST_TEST \
    "$ROOT/kernel/core/pmm.c" \
    "$ROOT/kernel/core/heap.c" \
    "$ROOT/tests/test_heap.c" \
    -o "$WORK/test_heap"
"$WORK/test_heap"

echo
echo "== timer unit tests (PIT divisor + tick accounting) =="
# timer.c is pure arch-neutral logic; it compiles and runs natively as-is.
"$HOSTCC" "${CFLAGS[@]}" \
    "$ROOT/kernel/core/timer.c" \
    "$ROOT/tests/test_timer.c" \
    -o "$WORK/test_timer"
"$WORK/test_timer"

echo
echo "== scheduler unit tests (ready queue + round-robin + slices) =="
# sched.c is the pure scheduler policy; the machine half is boot-tested, not here.
"$HOSTCC" "${CFLAGS[@]}" \
    "$ROOT/kernel/core/sched.c" \
    "$ROOT/tests/test_sched.c" \
    -o "$WORK/test_sched"
"$WORK/test_sched"

echo
echo "== block-layer unit tests (device I/O + registry + RAM disk + cache) =="
# -DBLOCK_HOST_TEST excludes the kernel glue (kmalloc + serial self-test); the
# pure core is driven directly over process memory.
"$HOSTCC" "${CFLAGS[@]}" -DBLOCK_HOST_TEST \
    "$ROOT/kernel/core/block.c" \
    "$ROOT/tests/test_block.c" \
    -o "$WORK/test_block"
"$WORK/test_block"

echo
echo "== SimpleFS unit tests (format/mount + files over the block layer) =="
# SimpleFS rests on the block layer; both are compiled with their host guards so
# the pure cores run natively over a RAM disk.
"$HOSTCC" "${CFLAGS[@]}" -DBLOCK_HOST_TEST -DSIMPLEFS_HOST_TEST \
    "$ROOT/kernel/core/block.c" \
    "$ROOT/kernel/core/simplefs.c" \
    "$ROOT/tests/test_simplefs.c" \
    -o "$WORK/test_simplefs"
"$WORK/test_simplefs"

echo
echo "== VFS unit tests (mount table + fd handles over SimpleFS) =="
"$HOSTCC" "${CFLAGS[@]}" -DBLOCK_HOST_TEST -DSIMPLEFS_HOST_TEST -DVFS_HOST_TEST \
    "$ROOT/kernel/core/block.c" \
    "$ROOT/kernel/core/simplefs.c" \
    "$ROOT/kernel/core/vfs.c" \
    "$ROOT/tests/test_vfs.c" \
    -o "$WORK/test_vfs"
"$WORK/test_vfs"

echo
echo "== networking unit tests (checksum + Ethernet/ARP/IPv4/ICMP/UDP loopback) =="
# net.c is a pure protocol stack; -DNET_HOST_TEST excludes the serial self-test.
"$HOSTCC" "${CFLAGS[@]}" -DNET_HOST_TEST \
    "$ROOT/kernel/core/net.c" \
    "$ROOT/tests/test_net.c" \
    -o "$WORK/test_net"
"$WORK/test_net"

echo
echo "== capability unit tests (object-capability engine) =="
# cap.c is a pure capability engine; -DCAP_HOST_TEST excludes the serial self-test.
"$HOSTCC" "${CFLAGS[@]}" -DCAP_HOST_TEST \
    "$ROOT/kernel/core/cap.c" \
    "$ROOT/tests/test_cap.c" \
    -o "$WORK/test_cap"
"$WORK/test_cap"

echo
echo "== container unit tests (service manager over capability domains) =="
# container.c rests on the capability engine; both compile with their host guards.
"$HOSTCC" "${CFLAGS[@]}" -DCAP_HOST_TEST -DCONTAINER_HOST_TEST \
    "$ROOT/kernel/core/cap.c" \
    "$ROOT/kernel/core/container.c" \
    "$ROOT/tests/test_container.c" \
    -o "$WORK/test_container"
"$WORK/test_container"

echo
echo "== validation-toolkit unit tests (PRNG + fault injection + fuzz driver) =="
# validate.c is a pure validation toolkit; -DVALIDATE_HOST_TEST excludes the glue.
"$HOSTCC" "${CFLAGS[@]}" -DVALIDATE_HOST_TEST \
    "$ROOT/kernel/core/validate.c" \
    "$ROOT/tests/test_validate.c" \
    -o "$WORK/test_validate"
"$WORK/test_validate"

echo "PASS: host unit tests"
