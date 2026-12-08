OUTPUT_FORMAT(elf64-littleaarch64)
OUTPUT_ARCH(aarch64)
ENTRY(_start)
SECTIONS {
  . = 0x40080000;
  .text ALIGN(4K) : { *(.text.entry) *(.text .text.*) }
  .rodata ALIGN(4K) : { *(.rodata .rodata.*) }
  .limine_requests ALIGN(8) : { KEEP(*(.limine_requests)) }
  .data ALIGN(4K) : { *(.data .data.*) }
  .bss ALIGN(4K) (NOLOAD) : { *(COMMON) *(.bss.stack) *(.bss .bss.*) }
  /DISCARD/ : { *(.eh_frame) *(.note*) *(.comment) }
}
