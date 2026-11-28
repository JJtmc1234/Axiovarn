/* SPDX-License-Identifier: GPL-3.0-only */
/* Axiovarn x86-64 kernel linker script (L06-W01).
 * Higher-half kernel at 0xffffffff80000000, loaded by Limine.
 * Section names the boot code (W02) must use for Limine data:
 *   .limine_requests_start, .limine_requests, .limine_requests_end
 * The entry symbol is _start (kernel/arch/x86_64/boot.c).
 */
OUTPUT_FORMAT(elf64-x86-64)
OUTPUT_ARCH(i386:x86-64)
ENTRY(_start)

PHDRS
{
    limine_requests PT_LOAD FLAGS(6);  /* RW: Limine writes responses here */
    text            PT_LOAD FLAGS(5);  /* R X */
    rodata          PT_LOAD FLAGS(4);  /* R   */
    data            PT_LOAD FLAGS(6);  /* RW  */
}

SECTIONS
{
    . = 0xffffffff80000000;
    __kernel_start = .;

    .limine_requests : {
        __limine_start = .;
        KEEP(*(.limine_requests_start))
        __limine_reqs_start = .;
        KEEP(*(.limine_requests))
        __limine_reqs_end = .;
        KEEP(*(.limine_requests_end))
        __limine_end = .;
    } :limine_requests

    . = ALIGN(CONSTANT(MAXPAGESIZE));
    .text : {
        __text_start = .;
        *(.text .text.*)
        __text_end = .;
    } :text

    . = ALIGN(CONSTANT(MAXPAGESIZE));
    .rodata : {
        __rodata_start = .;
        *(.rodata .rodata.*)
        __rodata_end = .;
    } :rodata

    . = ALIGN(CONSTANT(MAXPAGESIZE));
    .data : {
        __data_start = .;
        *(.data .data.*)
    } :data

    .bss : {
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        __bss_end = .;
    } :data

    __kernel_end = .;

    /DISCARD/ : {
        *(.eh_frame*)
        *(.note .note.*)
        *(.comment)
    }
}

/* Layout checks: a wrong section order or alignment must fail the link. */
ASSERT(__limine_start == __kernel_start,
       "limine_requests must be the first thing at __kernel_start")
ASSERT(__limine_reqs_start > __limine_start,
       "limine start marker (.limine_requests_start) is missing or empty")
ASSERT(__limine_end > __limine_reqs_end,
       "limine end marker (.limine_requests_end) is missing or empty")
ASSERT(__limine_reqs_end >= __limine_reqs_start,
       "limine requests are out of order")
ASSERT((__kernel_start & (CONSTANT(MAXPAGESIZE) - 1)) == 0, "kernel start not page aligned")
ASSERT((__text_start   & (CONSTANT(MAXPAGESIZE) - 1)) == 0, "text segment not page aligned")
ASSERT((__rodata_start & (CONSTANT(MAXPAGESIZE) - 1)) == 0, "rodata segment not page aligned")
ASSERT((__data_start   & (CONSTANT(MAXPAGESIZE) - 1)) == 0, "data segment not page aligned")
