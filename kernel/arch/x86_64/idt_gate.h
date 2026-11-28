/* SPDX-License-Identifier: GPL-3.0-only */
/* IDT gate encoding. Pure, host-testable: no hardware access, only <stdint.h>. */
#ifndef AX_IDT_GATE_H
#define AX_IDT_GATE_H

#include <stdint.h>

#define AX_IDT_TYPE_INTERRUPT 0xE /* clears IF on entry */
#define AX_IDT_TYPE_TRAP      0xF /* leaves IF unchanged */

/* 16-byte 64-bit gate descriptor (Intel SDM vol 3, 6.14.1). */
struct ax_idt_entry {
	uint16_t offset_low;   /* handler bits 0..15 */
	uint16_t selector;     /* code segment selector */
	uint8_t  ist;          /* bits 0..2 IST index, rest zero */
	uint8_t  type_attr;    /* P | DPL<<5 | type */
	uint16_t offset_mid;   /* handler bits 16..31 */
	uint32_t offset_high;  /* handler bits 32..63 */
	uint32_t reserved;
} __attribute__((packed));

_Static_assert(sizeof(struct ax_idt_entry) == 16, "IDT entry must be 16 bytes");

static inline void ax_idt_set_gate(struct ax_idt_entry *e, uint64_t handler,
				   uint16_t sel, uint8_t ist, uint8_t type,
				   uint8_t dpl)
{
	e->offset_low  = (uint16_t)(handler & 0xFFFF);
	e->selector    = sel;
	e->ist         = ist & 0x7;
	e->type_attr   = (uint8_t)(0x80 | ((dpl & 3) << 5) | (type & 0xF));
	e->offset_mid  = (uint16_t)((handler >> 16) & 0xFFFF);
	e->offset_high = (uint32_t)(handler >> 32);
	e->reserved    = 0;
}

#endif
