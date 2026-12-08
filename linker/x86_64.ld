OUTPUT_FORMAT(elf64-x86-64)
OUTPUT_ARCH(i386:x86-64)
ENTRY(_start)
SECTIONS {
  /* Higher-half kernel base. The Limine protocol forbids lower-half program
     headers; the top 2 GiB also matches the -mcmodel=kernel code model. */
  . = 0xffffffff80000000;
  /* Page-aligned section boundaries, used by paging activation to map the
     kernel image with W^X permissions: [start,text_end) executable/read-only,
     [text_end,data_start) read-only, [data_start,end) writable/no-execute. */
  __kernel_start = .;
  .text ALIGN(4K) : { *(.text.entry) *(.text .text.*) }
  . = ALIGN(4K);
  __kernel_text_end = .;
  .rodata ALIGN(4K) : { *(.rodata .rodata.*) }
  .limine_requests ALIGN(8) : { KEEP(*(.limine_requests)) }
  . = ALIGN(4K);
  __kernel_data_start = .;
  .data ALIGN(4K) : { *(.data .data.*) }
  .bss ALIGN(4K) (NOLOAD) : { *(COMMON) *(.bss.stack) *(.bss .bss.*) }
  . = ALIGN(4K);
  __kernel_end = .;
  /DISCARD/ : { *(.eh_frame) *(.note*) *(.comment) }
}
