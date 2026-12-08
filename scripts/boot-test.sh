#!/usr/bin/env bash
# Copyright (C) 2026 Turrpo (turrpo.com)
# Automated boot test: boot the ISO headless in QEMU with a timeout, capture the
# serial log, and assert the kernel reached its safe halt with every subsystem
# self-test green and no CPU panic. The kernel halts rather than exits, so the
# run is time-bounded. Requires tools/limine (see docs/BOOT.md), qemu, xorriso.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ARCH="${ARCH:-x86_64}"
ISO="$ROOT/build/$ARCH/turrpo-$ARCH.iso"
LOG="$(mktemp)"
trap 'rm -f "$LOG"' EXIT

if [[ "$ARCH" != x86_64 ]]; then
  echo "boot-test is wired for x86_64 only (AArch64 Limine boot is a follow-on task)." >&2
  exit 2
fi
[[ -f "$ISO" ]] || { echo "Build the ISO first: make ARCH=x86_64 iso" >&2; exit 1; }
command -v qemu-system-x86_64 >/dev/null || { echo "qemu-system-x86_64 is required" >&2; exit 1; }

TIMEOUT="${BOOT_TIMEOUT:-20}"
echo "Booting $ISO headless (${TIMEOUT}s cap)..."
timeout "$TIMEOUT" qemu-system-x86_64 -machine q35 -m 2G -smp 2 \
  -cdrom "$ISO" -boot d -serial file:"$LOG" \
  -display none -no-reboot -no-shutdown >/dev/null 2>&1 || true

echo "----- kernel serial output -----"
sed 's/\r$//' "$LOG" | sed -n '/TURRPO OS/,$p'
echo "--------------------------------"

fail=0
need() { grep -qF "$1" "$LOG" || { echo "MISSING: $1" >&2; fail=1; }; }
need "[BOOT] Entry point reached"
need "[CPU] x86_64 GDT+TSS installed"
need "[IRQ] 8259 PIC remapped"
need "[MM][SELFTEST] PASS"
need "[HEAP][SELFTEST] PASS"
need "[VMM][SELFTEST] PASS"
need "[PAGING][SELFTEST] PASS"
need "[BLOCK][SELFTEST] PASS"
need "[SIMPLEFS][SELFTEST] PASS"
need "[VFS][SELFTEST] PASS"
need "[NET][SELFTEST] PASS"
need "[CAP][SELFTEST] PASS"
need "[CONTAINER][SELFTEST] PASS"
need "[VALIDATE][SELFTEST] PASS"
need "[TIMER][SELFTEST] PASS"
need "[SCHED][SELFTEST] PASS"
need "Hello from ring 3 (user mode)"
need "[USERMODE][SELFTEST] PASS"
need "TURRPO: HALTING SAFELY"
if grep -qF "[TURRPO PANIC]" "$LOG"; then echo "FAIL: kernel panicked" >&2; fail=1; fi

if [[ $fail -eq 0 ]]; then
  echo "PASS: boot reached safe halt with all self-tests green"
else
  echo "BOOT TEST FAILED" >&2
  exit 1
fi
