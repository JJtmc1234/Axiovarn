/* SPDX-License-Identifier: MIT */
#include "axtest.h"
#ifndef HAVE_IDT
int run_idt(void) { AXT_BEGIN("host_idt"); AXT_SKIP("implementation_not_available"); AXT_END(); return 0; }
#else
#include <stddef.h>
#include <string.h>
#include "idt_gate.h"

int run_idt(void)
{
    struct ax_idt_entry e;
    unsigned char raw[16];
    AXT_BEGIN("host_idt");
    AXT_EQ("size_16", sizeof(e), 16);
    AXT_EQ("off_selector", offsetof(struct ax_idt_entry, selector), 2);
    AXT_EQ("off_ist", offsetof(struct ax_idt_entry, ist), 4);
    AXT_EQ("off_type_attr", offsetof(struct ax_idt_entry, type_attr), 5);
    AXT_EQ("off_offset_mid", offsetof(struct ax_idt_entry, offset_mid), 6);
    AXT_EQ("off_offset_high", offsetof(struct ax_idt_entry, offset_high), 8);
    AXT_EQ("off_reserved", offsetof(struct ax_idt_entry, reserved), 12);

    memset(&e, 0xAA, sizeof e);   /* garbage must be fully overwritten */
    ax_idt_set_gate(&e, 0xFFFFFFFF80123456ull, 0x08, 1, AX_IDT_TYPE_INTERRUPT, 0);
    AXT_EQ("offset_low", e.offset_low, 0x3456);
    AXT_EQ("offset_mid", e.offset_mid, 0x8012);
    AXT_EQ("offset_high", e.offset_high, 0xFFFFFFFFu);
    AXT_EQ("selector", e.selector, 0x08);
    AXT_EQ("ist1", e.ist, 1);
    AXT_EQ("type_attr_intr_dpl0", e.type_attr, 0x8E);
    AXT_EQ("reserved_cleared", e.reserved, 0);

    memcpy(raw, &e, 16);
    {
        const unsigned char want[16] = { 0x56,0x34, 0x08,0x00, 0x01, 0x8E, 0x12,0x80, 0xFF,0xFF,0xFF,0xFF, 0,0,0,0 };
        AXT_CHECK("raw_bytes_little_endian", memcmp(raw, want, 16) == 0);
    }

    ax_idt_set_gate(&e, 0, 0, 0, AX_IDT_TYPE_TRAP, 3);
    AXT_EQ("type_attr_trap_dpl3", e.type_attr, 0xEF);
    ax_idt_set_gate(&e, 0, 0, 0, AX_IDT_TYPE_INTERRUPT, 3);
    AXT_EQ("type_attr_intr_dpl3_int80_style", e.type_attr, 0xEE);
    ax_idt_set_gate(&e, 0, 0, 0xFF, AX_IDT_TYPE_INTERRUPT, 0);
    AXT_EQ("ist_masked_to_3_bits", e.ist, 7);
    ax_idt_set_gate(&e, 0, 0, 0, 0x1E, 0);
    AXT_EQ("type_masked_to_4_bits", e.type_attr, 0x8E);
    ax_idt_set_gate(&e, 0, 0, 0, AX_IDT_TYPE_INTERRUPT, 7);
    AXT_EQ("dpl_masked_to_2_bits", e.type_attr, 0xEE);
    AXT_CHECK("present_bit_always_set", (e.type_attr & 0x80) != 0);
    ax_idt_set_gate(&e, 0xFFFFFFFFFFFFFFFFull, 0xFFFF, 0, AX_IDT_TYPE_INTERRUPT, 0);
    AXT_CHECK("max_handler_roundtrip", e.offset_low == 0xFFFF && e.offset_mid == 0xFFFF && e.offset_high == 0xFFFFFFFFu);
    ax_idt_set_gate(&e, 0x0000000100000000ull, 8, 0, AX_IDT_TYPE_INTERRUPT, 0);
    AXT_CHECK("bit32_goes_to_offset_high", e.offset_low == 0 && e.offset_mid == 0 && e.offset_high == 1);
    {
        uint64_t rt;
        ax_idt_set_gate(&e, 0xFFFF800012345678ull, 8, 0, AX_IDT_TYPE_INTERRUPT, 0);
        rt = (uint64_t)e.offset_low | ((uint64_t)e.offset_mid << 16) | ((uint64_t)e.offset_high << 32);
        AXT_EQ("handler_reassembles", rt, 0xFFFF800012345678ull);
    }
    AXT_END();
    return axt.fail ? 1 : 0;
}
#endif
