# TURRPO OS kernel

These are the notes for the TURRPO OS kernel. Read them carefully, as they
tell you what this is about, how to build the kernel, and what to do if
something goes wrong.

TURRPO OS is experimental and is built and tested against QEMU only. Nothing
here deploys to physical or production machines; do not boot it on a production
host.

## What is TURRPO OS?

TURRPO OS is an independent, modular server kernel for the x86_64 and AArch64
architectures, written in C, Rust and Assembly. It boots via the Limine
protocol into a higher-half kernel and brings up its own memory management,
interrupts and timer, scheduler, user mode, storage, networking, a security
layer and a cloud runtime. It is a modular monolith: subsystem boundaries are
explicit, but trusted kernel modules run in kernel privilege. The two CPU ports
share subsystem interfaces, not machine-specific code.

## On what hardware does it run?

The x86_64 port is the primary target and boots under QEMU (`q35`, BIOS or UEFI
via Limine). The AArch64 port has a separate early-entry and PL011 UART path for
the QEMU `virt` machine and is an integration target. Neither port is intended
for real hardware yet.

## Documentation

- `docs/BOOT.md` — toolchain setup, the Limine ISO recipe, and boot requirements
- `docs/ROADMAP.md` — subsystems and planned work
- `docs/STATUS.md` — per-feature implementation status

## Installing the kernel source

Clone the repository and work from its top directory. Downloaded archives are
untrusted; extract them into their own directory. The source tree is laid out
as:

- `kernel/core` — architecture-neutral kernel code
- `kernel/arch/<arch>` — per-architecture CPU setup
- `kernel/include` — kernel headers
- `boot/<arch>` — entry assembly
- `drivers/serial` — early console drivers
- `rust/kernel-core` — `no_std` Rust module
- `linker` — per-architecture linker scripts
- `scripts` — build, packaging and QEMU helpers
- `tests` — host unit tests

## Software requirements

On a Debian/Ubuntu host:

```sh
sudo apt update
sudo apt install -y build-essential make git xorriso qemu-system-x86 qemu-system-arm gdb binutils
```

Place a Limine release (the `limine` utility plus its BIOS/UEFI files) in
`tools/limine/` as described in `docs/BOOT.md`. Cross compilers
(`x86_64-elf-gcc`, `aarch64-elf-gcc`) are used by default; a host `gcc` can be
substituted for a local x86_64 compile.

## Build directory for the kernel

Build outputs are written under `build/<arch>/`. `make clean` removes the whole
`build/` tree.

## Configuring the kernel

Select the architecture with `ARCH` (`x86_64` or `aarch64`). The toolchain
programs can be overridden on the command line:

```sh
make ARCH=x86_64                      # cross toolchain
make ARCH=x86_64 CC=gcc AS=gcc LD=gcc # host gcc for a local compile
```

## Compiling the kernel

```sh
make ARCH=x86_64              # build build/x86_64/kernel.elf
make ARCH=x86_64 iso         # package a bootable ISO
make ARCH=x86_64 run         # launch it in QEMU
```

Verification targets:

```sh
make unit                    # host unit tests for the architecture-neutral code
make ARCH=x86_64 test        # ELF/symbol smoke test
make ARCH=x86_64 boot-test   # headless QEMU boot, asserts every self-test
make ARCH=x86_64 repro       # confirm the build is byte-for-byte reproducible
```

## If something goes wrong

The kernel writes a full log to the serial port (COM1 on x86_64) and halts
safely rather than exiting. `make ARCH=x86_64 boot-test` captures that log and
checks that every subsystem self-test reported `PASS` and that the CPU did not
panic; a `[TURRPO PANIC]` line in the log identifies a fault with its vector and
diagnostics. If a build fails, re-run with the host `gcc` overrides above to
isolate toolchain issues, and see `docs/BOOT.md` for the two hard boot
requirements (a higher-half link address and no SSE/MMX/x87 code generation).
