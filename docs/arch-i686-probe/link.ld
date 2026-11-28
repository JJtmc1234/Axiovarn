/* SPDX-License-Identifier: GPL-3.0-or-later */
ENTRY(_start)
SECTIONS { . = 1M; .mb2 : { *(.mb2) } .text : { *(.text*) } .rodata : { *(.rodata*) } .limine_requests : { *(.limine_requests) } .data : { *(.data*) } .bss : { *(.bss*) } /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) } }
