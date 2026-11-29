/* SPDX-License-Identifier: MIT */
/* Host self-check: which IST each IDT vector gets (labelled "host", not QEMU). Pure code only: gdt.h and idt_gate.h.
 * Build: gcc -Ikernel/include -Ikernel/arch/x86_64 this.c */
#include <stdio.h>
#include <sys/prctl.h>
#include <ax/gdt.h>
#include "idt_gate.h"

static int fails;
#define CHECK(name, cond) do { int ok_ = !!(cond); printf("AXV-TEST %s host-idtist.%s\n", ok_ ? "PASS" : "FAIL", name); if (!ok_) fails++; } while (0)

int main(void)
{
	prctl(PR_SET_DUMPABLE, 0);   /* no core dumps from host tests */
	printf("AXV-TEST BEGIN host-idtist\n");
	CHECK("indices", AX_IST_DF == 1 && AX_IST_NMI == 2 && AX_IST_MC == 3);
	CHECK("vec18_mc_is_3", ax_gdt_ist_for_vector(18) == 3);
	CHECK("vec8_df_is_1", ax_gdt_ist_for_vector(8) == 1);
	CHECK("vec2_nmi_is_2", ax_gdt_ist_for_vector(2) == 2);
	int others_zero = 1, nonzero = 0;
	for (unsigned v = 0; v < 256; v++) {
		unsigned i = ax_gdt_ist_for_vector(v);
		if (i) nonzero++;
		if (v != 2 && v != 8 && v != 18 && i != 0) others_zero = 0;
	}
	CHECK("all_other_253_vectors_zero", others_zero && nonzero == 3);
	CHECK("out_of_range_vector_zero", ax_gdt_ist_for_vector(256) == 0 && ax_gdt_ist_for_vector(0xFFFFFFFFu) == 0);
	/* the gate encoder puts the index in the ist byte (bits 0..2) */
	struct ax_idt_entry e;
	ax_idt_set_gate(&e, 0xFFFFFFFF80001234ull, AX_SEL_KCODE, ax_gdt_ist_for_vector(18), AX_IDT_TYPE_INTERRUPT, 0);
	CHECK("gate18_ist_byte_3", e.ist == 3 && e.selector == AX_SEL_KCODE && e.type_attr == 0x8E);
	ax_idt_set_gate(&e, 0, AX_SEL_KCODE, ax_gdt_ist_for_vector(8), AX_IDT_TYPE_INTERRUPT, 0);
	CHECK("gate8_ist_byte_1", e.ist == 1);
	ax_idt_set_gate(&e, 0, AX_SEL_KCODE, ax_gdt_ist_for_vector(2), AX_IDT_TYPE_INTERRUPT, 0);
	CHECK("gate2_ist_byte_2", e.ist == 2);
	ax_idt_set_gate(&e, 0, AX_SEL_KCODE, ax_gdt_ist_for_vector(14), AX_IDT_TYPE_INTERRUPT, 0);
	CHECK("gate14_ist_byte_0", e.ist == 0);
	printf("AXV-TEST END host-idtist fail=%d\n", fails);
	return fails != 0;
}
