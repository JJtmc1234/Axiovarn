/* SPDX-License-Identifier: MIT */
#include "axtest.h"
#ifndef HAVE_GDT
int run_gdt(void) { AXT_BEGIN("host_gdt"); AXT_SKIP("implementation_not_available"); AXT_END(); return 0; }
#else
#include <stddef.h>
#include <ax/gdt.h>

/* Expected values are hand-computed from the Intel SDM descriptor layout, not from the encoder. */
int run_gdt(void)
{
    uint64_t t[2];
    AXT_BEGIN("host_gdt");
    AXT_EQ("null_desc_is_zero", ax_gdt_seg_desc(0, 0, 0, 0), 0);
    AXT_EQ("kcode64", ax_gdt_seg_desc(0, 0xFFFFF, 0x9A, 0xA), 0x00AF9A000000FFFFull);
    AXT_EQ("kdata", ax_gdt_seg_desc(0, 0xFFFFF, 0x92, 0xC), 0x00CF92000000FFFFull);
    AXT_EQ("ucode64", ax_gdt_seg_desc(0, 0xFFFFF, 0xFA, 0xA), 0x00AFFA000000FFFFull);
    AXT_EQ("udata", ax_gdt_seg_desc(0, 0xFFFFF, 0xF2, 0xC), 0x00CFF2000000FFFFull);
    AXT_EQ("base_limit_split_fields", ax_gdt_seg_desc(0x12345678, 0xABCDE, 0x9A, 0xC), 0x12CA9A345678BCDEull);
    AXT_EQ("base_all_ones", ax_gdt_seg_desc(0xFFFFFFFF, 0, 0, 0), 0xFF0000FFFFFF0000ull);
    AXT_EQ("limit_ignores_bits_above_20", ax_gdt_seg_desc(0, 0xFFF00000, 0, 0), 0);
    AXT_EQ("flags_high_nibble_ignored", ax_gdt_seg_desc(0, 0, 0, 0xF0), 0);
    AXT_EQ("access_byte_position", ax_gdt_seg_desc(0, 0, 0xFF, 0), 0x0000FF0000000000ull);

    ax_gdt_tss_desc(t, 0xFFFF800012345678ull, 0x67);
    AXT_EQ("tss_low_qword", t[0], 0x1200893456780067ull);
    AXT_EQ("tss_high_qword", t[1], 0xFFFF8000ull);
    ax_gdt_tss_desc(t, 0, 0x67);
    AXT_EQ("tss_zero_base_low", t[0], 0x0000890000000067ull);
    AXT_EQ("tss_zero_base_high", t[1], 0);
    ax_gdt_tss_desc(t, 0xFFFFFFFFFFFFFFFFull, 0xFFFFF);
    AXT_EQ("tss_max_high_qword", t[1], 0xFFFFFFFFull);
    AXT_CHECK("tss_type_is_available_tss64", ((t[0] >> 40) & 0xFF) == 0x89);

    AXT_EQ("sel_kcode", AX_SEL_KCODE, 0x08);
    AXT_EQ("sel_kdata", AX_SEL_KDATA, 0x10);
    AXT_EQ("sel_udata_rpl3", AX_SEL_UDATA, 0x1B);
    AXT_EQ("sel_ucode_rpl3", AX_SEL_UCODE, 0x23);
    AXT_EQ("sel_tss", AX_SEL_TSS, 0x28);
    AXT_EQ("tss_struct_size_104", sizeof(struct ax_tss), 104);
    AXT_EQ("tss_ist1_offset_36", offsetof(struct ax_tss, ist), 36);
    AXT_EQ("tss_rsp0_offset_4", offsetof(struct ax_tss, rsp), 4);
    AXT_EQ("tss_iomap_offset_102", offsetof(struct ax_tss, iomap_base), 102);
    AXT_END();
    return axt.fail ? 1 : 0;
}
#endif
