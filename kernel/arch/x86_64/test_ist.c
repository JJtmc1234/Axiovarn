/* SPDX-License-Identifier: GPL-3.0-only */
#ifdef AXV_SELFTEST
/* Suite arch_x86_64_ist: reads the LIVE IDT (sidt) and the LIVE TSS (sgdt + str) and checks the IST wiring:
 * #DF gate -> IST1, NMI -> IST2, #MC -> IST3, other sampled gates -> 0, and the three IST tops in the TSS
 * are set, 16-byte aligned and distinct. Reads only: no #MC is injected, nothing is crashed. Owner: L04-W01. */
#include "test_axv.h"
#include <ax/gdt.h>
#include "idt_gate.h"

struct dtr { uint16_t limit; uint64_t base; } __attribute__((packed));

unsigned axv_test_ist(void)
{
	struct axv_suite s;
	axv_begin(&s, "arch_x86_64_ist");

	struct dtr idtr, gdtr;
	__asm__ volatile("sidt %0" : "=m"(idtr));
	__asm__ volatile("sgdt %0" : "=m"(gdtr));
	uint16_t tr;
	__asm__ volatile("str %0" : "=r"(tr));

	const struct ax_idt_entry *idt = (const struct ax_idt_entry *)(uintptr_t)idtr.base;
	axv_check(&s, "idt_limit_256_gates", idtr.limit == 256 * sizeof(struct ax_idt_entry) - 1);
	axv_check(&s, "live_gate18_mc_ist3", (idt[18].ist & 7) == AX_IST_MC);
	axv_check(&s, "live_gate8_df_ist1", (idt[8].ist & 7) == AX_IST_DF);
	axv_check(&s, "live_gate2_nmi_ist2", (idt[2].ist & 7) == AX_IST_NMI);
	int others = 1;
	static const unsigned sample[] = { 0, 1, 3, 6, 13, 14, 16, 17, 19, 32, 48, 128, 255 };
	for (unsigned i = 0; i < sizeof(sample) / sizeof(sample[0]); i++)
		others &= (idt[sample[i]].ist & 7) == 0;
	axv_check(&s, "live_other_sampled_gates_ist0", others);
	axv_check(&s, "all_gates_match_pure_mapping", ({
		int ok = 1;
		for (unsigned v = 0; v < 256; v++)
			ok &= (idt[v].ist & 7) == ax_gdt_ist_for_vector(v);
		ok; }));

	axv_check(&s, "tr_is_tss_selector", tr == AX_SEL_TSS);
	const uint64_t *g = (const uint64_t *)(uintptr_t)gdtr.base;
	uint64_t lo = g[tr / 8], hi = g[tr / 8 + 1];
	uint64_t base = ((lo >> 16) & 0xFFFFFF) | (((lo >> 56) & 0xFF) << 24) | (hi << 32);
	const struct ax_tss *t = (const struct ax_tss *)(uintptr_t)base;
	uint64_t d = t->ist[AX_IST_DF - 1], n = t->ist[AX_IST_NMI - 1], m = t->ist[AX_IST_MC - 1];
	axv_check(&s, "live_tss_ist_set", d && n && m);
	axv_check(&s, "live_tss_ist_16_aligned", !(d & 15) && !(n & 15) && !(m & 15));
	axv_check(&s, "live_tss_ist_distinct", d != n && d != m && n != m);
	axv_check(&s, "live_tss_ist4_7_unused", !t->ist[3] && !t->ist[4] && !t->ist[5] && !t->ist[6]);
	axv_check(&s, "ist_top_api_matches_live_tss", ax_gdt_ist_top(AX_IST_DF) == d &&
		  ax_gdt_ist_top(AX_IST_NMI) == n && ax_gdt_ist_top(AX_IST_MC) == m);
	axv_end(&s);
	return s.fail;
}
#endif
