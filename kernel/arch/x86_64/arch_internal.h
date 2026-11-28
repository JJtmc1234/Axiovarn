/* SPDX-License-Identifier: GPL-3.0-only */
/* Internal init entry points of the x86-64 arch unit, called by arch_init().
 * Owner: L04-W14. Each named function is implemented by the listed worker.
 * Include as "arch_internal.h" from files in kernel/arch/x86_64/. */
#ifndef AX_ARCH_X86_64_INTERNAL_H
#define AX_ARCH_X86_64_INTERNAL_H

#include <stdint.h>

void ax_gdt_init(void);                      /* W01 gdt.c */
void ax_idt_init(void);                      /* W02 idt.c */
void ax_exceptions_init(void);               /* W03 exception.c */
/* ax_pic_disable() and ax_pic_spurious_irq: W04, declared in pic.h */
void ax_lapic_init(uint64_t hhdm_offset);    /* W05 lapic.c; takes MADT base from ax_acpi_lapic_base() */
void ax_irq_init(void);                      /* W10 irq.c */

/* ax_acpi_madt_init / ax_acpi_apply_nmi / ax_acpi_lapic_base: W06, madt_glue.h */

#endif
