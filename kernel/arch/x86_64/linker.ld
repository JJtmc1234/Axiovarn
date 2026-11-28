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
        KEEP(*(.limine_requests_start))
        KEEP(*(.limine_requests))
        KEEP(*(.limine_requests_end))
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
