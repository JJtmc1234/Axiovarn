/* SPDX-License-Identifier: GPL-3.0-only */
/* IDT setup and common interrupt entry (C side). Stubs are in isr.S. */
#include <stdint.h>
#include <ax/cpu.h>
#include <ax/irq.h>
#include <ax/gdt.h>
#include <ax/regs_layout.h>  /* compile-time pins of struct ax_regs offsets */
#include "arch_internal.h"
#include "idt_gate.h"


struct ax_idtr {
	uint16_t limit;
	uint64_t base;
} __attribute__((packed));

/* From isr.S: addresses of the 256 entry stubs. */
extern const uint64_t ax_isr_stub_table[256];

/* W03 (exception.c); ax_irq_dispatch is declared in ax/irq.h (W10). */
void ax_exception_dispatch(struct ax_regs *r);

static struct ax_idt_entry ax_idt[256] __attribute__((aligned(16)));

/* Called from isr.S with interrupts off. Returns the frame to resume: for
 * exceptions (0..31) the same frame; for IRQs whatever ax_irq_dispatch
 * returns (the same frame, or another one chosen by the scheduler). isr.S
 * switches rsp to the returned frame before popping, so it need not be on
 * the current stack. */
struct ax_regs *ax_isr_common(struct ax_regs *r)
{
	if (r->vector < 32) {
		ax_exception_dispatch(r);
		return r;
	}
	return ax_irq_dispatch(r);
}

void ax_idt_init(void)
{
	for (int v = 0; v < 256; v++) {
		uint8_t ist = 0;
		if (v == 8)
			ist = AX_IST_DF;
		else if (v == 2)
			ist = AX_IST_NMI;
		/* Interrupt gates, DPL 0. int3 (3) and into (4) get DPL 3
		 * later when userspace exists. */
		ax_idt_set_gate(&ax_idt[v], ax_isr_stub_table[v], AX_SEL_KCODE,
				ist, AX_IDT_TYPE_INTERRUPT, 0);
	}
	struct ax_idtr idtr = { sizeof(ax_idt) - 1, (uint64_t)(uintptr_t)ax_idt };
	__asm__ volatile("lidt %0" : : "m"(idtr) : "memory");
}
