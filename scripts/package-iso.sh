#!/usr/bin/env bash
# Copyright (C) 2026 Turrpo (turrpo.com)
# Build a hybrid BIOS+UEFI bootable ISO using Limine, following Limine's own
# documented recipe. The UEFI boot partition also makes the image's partition
# layout acceptable to `limine bios-install` (a BIOS-only El Torito image placed
# its protective-MBR partition at sector 1, which bios-install rejects).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ARCH="${ARCH:-x86_64}"
LIMINE_DIR="${LIMINE_DIR:-$ROOT/tools/limine}"
OUT="$ROOT/build/$ARCH/turrpo-$ARCH.iso"
STAGE="$ROOT/build/$ARCH/iso-root"

if [[ "$ARCH" != x86_64 ]]; then
  echo "Limine ISO packaging is currently wired for x86_64. AArch64 UEFI packaging is documented as a follow-on integration task." >&2
  exit 2
fi

for f in limine-bios-cd.bin limine-bios.sys limine-uefi-cd.bin BOOTX64.EFI limine; do
  [[ -f "$LIMINE_DIR/$f" ]] || { echo "Missing $LIMINE_DIR/$f. See docs/BOOT.md" >&2; exit 1; }
done

rm -rf "$STAGE"
mkdir -p "$STAGE/boot/limine" "$STAGE/EFI/BOOT"
cp "$ROOT/build/$ARCH/kernel.elf"        "$STAGE/boot/kernel.elf"
cp "$ROOT/limine.conf"                   "$STAGE/boot/limine/limine.conf"
cp "$LIMINE_DIR/limine-bios.sys"         "$STAGE/boot/limine/limine-bios.sys"
cp "$LIMINE_DIR/limine-bios-cd.bin"      "$STAGE/boot/limine/limine-bios-cd.bin"
cp "$LIMINE_DIR/limine-uefi-cd.bin"      "$STAGE/boot/limine/limine-uefi-cd.bin"
cp "$LIMINE_DIR/BOOTX64.EFI"             "$STAGE/EFI/BOOT/BOOTX64.EFI"

xorriso -as mkisofs -R -r -J \
  -b boot/limine/limine-bios-cd.bin \
  -no-emul-boot -boot-load-size 4 -boot-info-table -hfsplus \
  -apm-block-size 2048 \
  --efi-boot boot/limine/limine-uefi-cd.bin \
  -efi-boot-part --efi-boot-image \
  --protective-msdos-label \
  "$STAGE" -o "$OUT"

"$LIMINE_DIR/limine" bios-install "$OUT"
echo "Created $OUT"
