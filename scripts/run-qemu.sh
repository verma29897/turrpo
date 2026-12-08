#!/usr/bin/env bash
# Copyright (C) 2026 Turrpo (turrpo.com)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ARCH="${ARCH:-x86_64}"
ISO="$ROOT/build/$ARCH/turrpo-$ARCH.iso"
if [[ "$ARCH" == x86_64 ]]; then
  [[ -f "$ISO" ]] || { echo "Build ISO first: make ARCH=x86_64 iso" >&2; exit 1; }
  exec qemu-system-x86_64 -machine q35 -m 2G -smp 2 -cdrom "$ISO" -boot d -serial stdio -display none -no-reboot -no-shutdown
else
  echo "AArch64 QEMU boot requires an AArch64 UEFI firmware and Limine AArch64 EFI packaging; see docs/BOOT.md. The ELF can be inspected but this script will not pretend it is a bootable ISO." >&2
  exit 2
fi
