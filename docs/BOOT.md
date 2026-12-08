# Boot, ISO packaging and QEMU tests

The x86_64 image is boot-validated in QEMU with Limine 11.4.1. The full boot path (early console, GDT/TSS, IDT, PIC+IRQ, physical allocator,
slab heap, paging activation, storage, networking, the capability engine, the
container runtime, the timer, the scheduler and a ring-3 user program) runs to a
safe halt with every subsystem self-test reporting PASS; see `make boot-test`.

## Limine files

Pin one Limine release for reproducible builds. The files go in `tools/limine/`
(gitignored). To fetch them from the prebuilt binary branch and build the host
installer (no root required):

```sh
git clone --depth 1 --branch v11.x-binary \
    https://github.com/limine-bootloader/limine.git /tmp/limine-src
make -C /tmp/limine-src            # builds the `limine` host utility from limine.c
mkdir -p tools/limine
cp /tmp/limine-src/{limine,limine-bios.sys,limine-bios-cd.bin,limine-uefi-cd.bin,BOOTX64.EFI} \
   tools/limine/
```

`package-iso.sh` builds a **hybrid BIOS+UEFI** ISO (Limine's documented recipe);
the EFI boot partition also makes the image's partition layout acceptable to
`limine bios-install` (a BIOS-only El Torito image placed its protective-MBR
partition at sector 1, which `bios-install` rejects). `limine.conf` uses the
Limine protocol, enables serial output (headless diagnostics), and loads
`/boot/kernel.elf`.

The image includes Limine request markers, a base-revision request (revision 3),
and memory-map and HHDM requests. Their responses are validated at boot before
use: `mm_init` halts with a diagnostic if the base revision is unsupported or
either response is absent. The framebuffer, SMP, and firmware-table requests are
not yet added.

## Build requirements (x86_64)

Two constraints are mandatory for a Limine-bootable image and are encoded in the
Makefile and linker script:

- **Higher-half link address.** The kernel is linked at `0xffffffff80000000`
  (`linker/x86_64.ld`) and built with `-mcmodel=kernel`. The Limine protocol
  rejects lower-half program headers (`PANIC: elf: Lower half PHDRs are not
  allowed`).
- **No SSE/MMX/x87.** The kernel does not enable the FPU, so the compiler must
  not emit vector/FP instructions (`-mno-mmx -mno-sse -mno-sse2 -mno-80387`).
  Otherwise the first such instruction faults with `#UD` (vector 6) at CPL0.

## x86_64 build and boot

A cross toolchain (`x86_64-elf-gcc`) works, and so does the host compiler for a
local build:

```sh
make clean
make ARCH=x86_64 CC=gcc AS=gcc LD=gcc   # or CC=x86_64-elf-gcc LD=x86_64-elf-gcc
make ARCH=x86_64 test                   # ELF/symbol smoke test
make unit                               # host unit tests (pmm, vmm, heap)
make ARCH=x86_64 iso
make ARCH=x86_64 boot-test              # headless QEMU boot + self-test assertions
make ARCH=x86_64 run                    # interactive boot (serial on stdio)
```

`boot-test` boots the ISO headless with a timeout and asserts that every
subsystem self-test printed PASS and that no CPU panic occurred. QEMU runs an
emulated Q35 machine, two vCPUs, 2 GiB RAM, serial console, and no host disk
passthrough.

## AArch64 build

```sh
make clean
make ARCH=aarch64 CC=aarch64-elf-gcc LD=aarch64-elf-gcc
make ARCH=aarch64 test
```

The AArch64 early console targets the PL011 UART address used by QEMU's `virt` machine. Actual server hardware must discover its UART and interrupt controller from ACPI/Device Tree. AArch64 Limine UEFI ISO packaging and QEMU firmware integration are not yet wired into the scripts; do not treat the AArch64 ELF build as a boot-tested port.

## Debugging

For x86_64, add `-S -s` to the QEMU command and connect:

```sh
gdb build/x86_64/kernel.elf
(gdb) target remote :1234
(gdb) break kernel_main
(gdb) continue
```

## Safety

These scripts build local artifacts and run an emulator only. They do not flash disks, modify boot records on a physical host, SSH to servers, or deploy software.
