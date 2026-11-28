/* SPDX-License-Identifier: GPL-3.0-only */
/* AArch64 bring-up linker script (T041). QEMU loads the flat Image at RAM base
 * + 0x200000 = 0x40200000 (W07, observed), so link there. Physical addresses,
 * MMU off. Not the final kernel layout. */
OUTPUT_FORMAT(elf64-littleaarch64)
OUTPUT_ARCH(aarch64)
ENTRY(_start)

SECTIONS
{
    . = 0x40200000;
    .text : {
        *(.text.boot)
        *(.text .text.*)
    }
    . = ALIGN(16);
    .rodata : { *(.rodata .rodata.*) }
    . = ALIGN(16);
    .data : { *(.data .data.*) }
    . = ALIGN(16);
    __bss_start = .;
    .bss : { *(.bss .bss.*) *(COMMON) }
    . = ALIGN(16);
    __bss_end = .;
    . = . + 0x4000;                 /* 16 KiB boot stack */
    . = ALIGN(16);
    a64_stack_top = .;
    _end = .;
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
