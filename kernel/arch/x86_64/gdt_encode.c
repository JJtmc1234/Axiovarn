/* SPDX-License-Identifier: GPL-3.0-only */
/* Pure GDT/TSS descriptor encoders: no asm, no globals, host testable (T006, L04-W01). */
#include <ax/gdt.h>

#define ACC_PRESENT  0x80

uint64_t ax_gdt_seg_desc(uint32_t base, uint32_t limit, uint8_t access, uint8_t flags)
{
	uint64_t d = 0;
	d |= (uint64_t)(limit & 0xFFFF);
	d |= (uint64_t)(base & 0xFFFFFF) << 16;
	d |= (uint64_t)access << 40;
	d |= (uint64_t)((limit >> 16) & 0xF) << 48;
	d |= (uint64_t)(flags & 0xF) << 52;
	d |= (uint64_t)(base >> 24) << 56;
	return d;
}

void ax_gdt_tss_desc(uint64_t out[2], uint64_t base, uint32_t limit)
{
	/* Available 64-bit TSS: type 0x9, present, byte granularity. */
	out[0] = ax_gdt_seg_desc((uint32_t)base, limit, ACC_PRESENT | 0x09, 0);
	out[1] = base >> 32;
}
