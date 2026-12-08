#!/usr/bin/env bash
# Copyright (C) 2026 Turrpo (turrpo.com)
# reproducible-build check: build the kernel twice from a clean tree and
# confirm the two kernel.elf files are byte-for-byte identical. The build is
# designed to be deterministic -- no __DATE__/__TIME__ in the sources, and the
# link uses --build-id=none -- so any divergence is a real reproducibility bug.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
ARCH="${ARCH:-x86_64}"
CC="${CC:-gcc}"; AS="${AS:-gcc}"; LD="${LD:-gcc}"
MAKEARGS=(ARCH="$ARCH" CC="$CC" AS="$AS" LD="$LD")
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT

ELF="build/$ARCH/kernel.elf"

echo "Build 1/2..."
make "${MAKEARGS[@]}" clean >/dev/null
make "${MAKEARGS[@]}" all >/dev/null
cp "$ELF" "$OUT/a.elf"

echo "Build 2/2..."
make "${MAKEARGS[@]}" clean >/dev/null
make "${MAKEARGS[@]}" all >/dev/null
cp "$ELF" "$OUT/b.elf"

if cmp -s "$OUT/a.elf" "$OUT/b.elf"; then
  sz=$(wc -c < "$OUT/a.elf")
  sum=$(sha256sum "$OUT/a.elf" | cut -d' ' -f1)
  echo "PASS: reproducible build -- kernel.elf is byte-identical across two builds"
  echo "      size=${sz} bytes  sha256=${sum}"
else
  echo "FAIL: build is not reproducible (kernel.elf differs between builds)" >&2
  cmp "$OUT/a.elf" "$OUT/b.elf" || true
  exit 1
fi
