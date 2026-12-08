# Copyright (C) 2026 Turrpo (turrpo.com)
ARCH ?= x86_64
BUILD := build/$(ARCH)

ifeq ($(ARCH),x86_64)
CC = x86_64-elf-gcc
AS = x86_64-elf-gcc
LD = x86_64-elf-gcc
# -mno-mmx/-sse/-sse2/-80387: the kernel does not enable the FPU/SSE, so the
# compiler must not emit those instructions (they would #UD at CPL0).
CFLAGS := -std=c11 -O2 -Wall -Wextra -Werror -ffreestanding -fno-stack-protector -fno-pic -fno-pie -fno-builtin -fno-omit-frame-pointer -m64 -mno-red-zone -mno-mmx -mno-sse -mno-sse2 -mno-80387 -mcmodel=kernel -Ikernel/include
ASFLAGS := $(CFLAGS)
LDSCRIPT := linker/x86_64.ld
ARCH_SRC := kernel/arch/x86_64/arch.c kernel/arch/x86_64/exceptions.c kernel/arch/x86_64/gdt.c kernel/arch/x86_64/irq.c kernel/arch/x86_64/pit.c kernel/arch/x86_64/thread.c kernel/arch/x86_64/syscall.c kernel/arch/x86_64/vmm.c drivers/serial/x86_64.c
BOOT_SRC := boot/x86_64/entry.S
EXTRA_ASM := kernel/arch/x86_64/isr_stubs.S kernel/arch/x86_64/irq_stubs.S kernel/arch/x86_64/switch.S kernel/arch/x86_64/user.S
else ifeq ($(ARCH),aarch64)
CC = aarch64-elf-gcc
AS = aarch64-elf-gcc
LD = aarch64-elf-gcc
CFLAGS := -std=c11 -O2 -Wall -Wextra -Werror -ffreestanding -fno-stack-protector -fno-pic -fno-pie -fno-builtin -mgeneral-regs-only -Ikernel/include
ASFLAGS := $(CFLAGS)
LDSCRIPT := linker/aarch64.ld
ARCH_SRC := kernel/arch/aarch64/arch.c drivers/serial/aarch64.c
BOOT_SRC := boot/aarch64/entry.S
EXTRA_ASM := kernel/arch/aarch64/vector_stubs.S
else
$(error Unsupported ARCH '$(ARCH)'. Choose x86_64 or aarch64)
endif

C_SRC := kernel/core/kernel.c kernel/core/limine_requests.c kernel/core/pmm.c kernel/core/mm.c kernel/core/heap.c kernel/core/timer.c kernel/core/sched.c kernel/core/block.c kernel/core/simplefs.c kernel/core/vfs.c kernel/core/net.c kernel/core/cap.c kernel/core/container.c kernel/core/validate.c $(ARCH_SRC)
OBJ := $(patsubst %.c,$(BUILD)/%.o,$(C_SRC)) $(BUILD)/entry.o $(patsubst %.S,$(BUILD)/%.o,$(EXTRA_ASM))

.PHONY: all clean iso run test unit boot-test repro
all: $(BUILD)/kernel.elf

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# The Limine markers must bound the requests in address order within
# .limine_requests. -O2 may reorder top-level objects, so keep this unit in
# source order: start marker, requests, end marker.
$(BUILD)/kernel/core/limine_requests.o: CFLAGS += -fno-toplevel-reorder

$(BUILD)/entry.o: $(BOOT_SRC)
	@mkdir -p $(dir $@)
	$(AS) $(ASFLAGS) -c $< -o $@

$(BUILD)/%.o: %.S
	@mkdir -p $(dir $@)
	$(AS) $(ASFLAGS) -c $< -o $@

$(BUILD)/kernel.elf: $(OBJ) $(LDSCRIPT)
	$(LD) $(CFLAGS) -nostdlib -static -no-pie -Wl,-T,$(LDSCRIPT) -Wl,--build-id=none -Wl,-z,max-page-size=0x1000 $(OBJ) -o $@

iso: all
	ARCH=$(ARCH) ./scripts/package-iso.sh

run: iso
	ARCH=$(ARCH) ./scripts/run-qemu.sh

test: all
	ARCH=$(ARCH) ./scripts/smoke-test.sh

unit:
	./tests/run-tests.sh

boot-test: iso
	ARCH=$(ARCH) ./scripts/boot-test.sh

# verify the kernel build is byte-for-byte reproducible.
repro:
	ARCH=$(ARCH) CC=$(CC) AS=$(AS) LD=$(LD) ./scripts/repro-build.sh

clean:
	rm -rf build
