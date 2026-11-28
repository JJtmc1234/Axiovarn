/* SPDX-License-Identifier: GPL-3.0-only */
/* FADT parser and `_S5_` finder (T031 slice A). See acpi_fadt.h. The two parsers read only the buffer
 * they are given; all multi-byte reads are bytewise little endian; no loop is longer than the buffer. */
#include "acpi_fadt.h"

#define FADT_MIN_LEN 116u   /* through FLAGS (offset 112, 4 bytes) */

static u16 rd16(const u8 *p) { return (u16)(p[0] | (p[1] << 8)); }
static u32 rd32(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
static u64 rd64(const u8 *p) { return (u64)rd32(p) | ((u64)rd32(p + 4) << 32); }

static bool sum_ok(const u8 *p, u32 n)
{
    u8 s = 0;
    for (u32 i = 0; i < n; i++)
        s = (u8)(s + p[i]);
    return s == 0;
}

/* Field readers: offset beyond the table's length field means "absent" = 0. */
static u32 f32(const u8 *b, u32 len, u32 off) { return off + 4 <= len ? rd32(b + off) : 0; }

/* X_ GAS (12 bytes at off): usable only as nonzero I/O port <= 0xFFFF. Returns 1 and sets *port if so. */
static int xport(const u8 *b, u32 len, u32 off, u32 *port)
{
    if (off + 12 > len || b[off] != 1)
        return 0;
    u64 a = rd64(b + off + 4);
    if (a == 0 || a > 0xFFFF)
        return 0;
    *port = (u32)a;
    return 1;
}

static u32 pick_port(const u8 *b, u32 len, u32 legacy_off, u32 x_off)
{
    u32 p;
    if (xport(b, len, x_off, &p))
        return p;
    return f32(b, len, legacy_off);
}

int ax_fadt_parse(const u8 *buf, u32 len, struct ax_fadt_info *out)
{
    if (!buf || !out)
        return AX_FADT_E_ARGS;
    *out = (struct ax_fadt_info){0};
    if (len < FADT_MIN_LEN)
        return AX_FADT_E_SHORT;
    if (buf[0] != 'F' || buf[1] != 'A' || buf[2] != 'C' || buf[3] != 'P')
        return AX_FADT_E_SIG;
    u32 tl = rd32(buf + 4);
    if (tl < FADT_MIN_LEN)
        return AX_FADT_E_SHORT;
    if (tl > len || tl > ACPI_MAX_TABLE_LEN)
        return AX_FADT_E_LEN;
    if (!sum_ok(buf, tl))
        return AX_FADT_E_SUM;

    struct ax_fadt_info i = {0};
    i.revision = buf[8];
    i.length = tl;
    i.sci_int = rd16(buf + 46);
    i.smi_cmd = f32(buf, tl, 48);
    i.acpi_enable = buf[52];
    i.acpi_disable = buf[53];
    i.pm1_evt_len = buf[88];
    i.pm1_cnt_len = buf[89];
    i.flags = rd32(buf + 112);
    i.hw_reduced = (i.flags & AX_FADT_FLAG_HW_REDUCED) != 0;
    i.pm1a_evt_blk = pick_port(buf, tl, 56, 148);
    i.pm1b_evt_blk = pick_port(buf, tl, 60, 160);
    i.pm1a_cnt_blk = pick_port(buf, tl, 64, 172);
    i.pm1b_cnt_blk = pick_port(buf, tl, 68, 184);

    if (i.smi_cmd > 0xFFFF || i.pm1a_evt_blk > 0xFFFF || i.pm1b_evt_blk > 0xFFFF ||
        i.pm1a_cnt_blk > 0xFFFF || i.pm1b_cnt_blk > 0xFFFF)
        return AX_FADT_E_FIELD;
    if ((i.pm1a_evt_blk || i.pm1b_evt_blk) && i.pm1_evt_len < 4)
        return AX_FADT_E_FIELD;
    if ((i.pm1a_cnt_blk || i.pm1b_cnt_blk) && i.pm1_cnt_len < 2)
        return AX_FADT_E_FIELD;

    if (tl >= 129) {   /* RESET_REG at 116 (GAS) and RESET_VALUE at 128 exist from revision 2 */
        i.reset_reg.space_id = buf[116];
        i.reset_reg.bit_width = buf[117];
        i.reset_reg.bit_offset = buf[118];
        i.reset_reg.access_size = buf[119];
        i.reset_reg.address = rd64(buf + 120);
        i.reset_value = buf[128];
        i.reset_supported = (i.flags & AX_FADT_FLAG_RESET_REG_SUP) != 0 && i.reset_reg.space_id <= 2 &&
                            (i.reset_reg.bit_width == 8 || i.reset_reg.bit_width == 0) &&
                            i.reset_reg.address != 0 && (i.reset_reg.space_id != 1 || i.reset_reg.address <= 0xFFFF);
    }

    u64 d = 0;
    if (tl >= 148)
        d = rd64(buf + 140);
    if (d == 0)
        d = f32(buf, tl, 40);
    i.dsdt_phys = d;
    i.s5_status = AX_AML_E_NOTFOUND;
    *out = i;
    return AX_FADT_OK;
}

/* ---- minimal AML reader ---------------------------------------------------------------------- */

/* Integer object at p[0..end): ZeroOp, OneOp, BytePrefix, WordPrefix, DWordPrefix. Returns bytes used or 0. */
static u32 aml_int(const u8 *p, u32 avail, u32 *val)
{
    if (avail < 1)
        return 0;
    switch (p[0]) {
    case 0x00: *val = 0; return 1;
    case 0x01: *val = 1; return 1;
    case 0x0A: if (avail < 2) return 0; *val = p[1]; return 2;
    case 0x0B: if (avail < 3) return 0; *val = rd16(p + 1); return 3;
    case 0x0C: if (avail < 5) return 0; *val = rd32(p + 1); return 5;
    default: return 0;
    }
}

/* PkgLength at p: sets *plen (value, counts the encoding bytes themselves) and returns the number of
 * encoding bytes, or 0 if truncated or invalid. */
static u32 aml_pkglen(const u8 *p, u32 avail, u32 *plen)
{
    if (avail < 1)
        return 0;
    u32 follow = p[0] >> 6;
    if (avail < 1 + follow)
        return 0;
    if (follow == 0) {
        *plen = p[0] & 0x3F;
    } else {
        u32 v = p[0] & 0x0F;
        for (u32 k = 0; k < follow; k++)
            v |= (u32)p[1 + k] << (4 + 8 * k);
        *plen = v;
    }
    return 1 + follow;
}

int ax_aml_find_s5(const u8 *buf, u32 len, u8 *a, u8 *b)
{
    if (!buf || !a || !b)
        return AX_AML_E_ARGS;
    if (len < ACPI_SDT_HDR_LEN)
        return AX_AML_E_MALFORMED;
    if (buf[0] != 'D' || buf[1] != 'S' || buf[2] != 'D' || buf[3] != 'T')
        return AX_AML_E_MALFORMED;
    u32 tl = rd32(buf + 4);
    if (tl < ACPI_SDT_HDR_LEN || tl > len || tl > ACPI_MAX_TABLE_LEN || !sum_ok(buf, tl))
        return AX_AML_E_MALFORMED;

    int saw = 0;
    /* A NameOp is one byte before "_S5_" (optionally with a '\' root prefix between). */
    for (u32 i = ACPI_SDT_HDR_LEN + 1; i + 4 <= tl; i++) {
        if (buf[i] != '_' || buf[i + 1] != 'S' || buf[i + 2] != '5' || buf[i + 3] != '_')
            continue;
        u8 prev = buf[i - 1];
        if (prev == 0x5C) {
            if (i < ACPI_SDT_HDR_LEN + 2 || buf[i - 2] != 0x08)
                continue;
        } else if (prev != 0x08) {
            continue;
        }
        saw = 1;
        u32 q = i + 4;                         /* PackageOp */
        if (q >= tl || buf[q] != 0x12)
            continue;
        q++;
        u32 pl, n = aml_pkglen(buf + q, tl - q, &pl);
        if (n == 0 || pl < n + 1 || pl > tl - q)   /* pl counts its own encoding; must fit in the table */
            continue;
        u32 end = q + pl;
        q += n;
        if (q >= end || buf[q] < 2)            /* NumElements */
            continue;
        q++;
        u32 va, vb;
        u32 u = aml_int(buf + q, end - q, &va);
        if (u == 0 || va > 7)
            continue;
        q += u;
        u = aml_int(buf + q, end - q, &vb);
        if (u == 0 || vb > 7)
            continue;
        *a = (u8)va;
        *b = (u8)vb;
        return AX_AML_OK;
    }
    return saw ? AX_AML_E_MALFORMED : AX_AML_E_NOTFOUND;
}

/* ---- loader ------------------------------------------------------------------------------------ */

static int load_s5(const struct ax_acpi_mem *m, struct ax_fadt_info *i)
{
    if (i->dsdt_phys == 0)
        return AX_AML_E_NOTFOUND;
    u32 cap = m->max_table_len ? m->max_table_len : ACPI_MAX_TABLE_LEN;
    u64 ph = i->dsdt_phys;
    if (ph >= ACPI_PHYS_LIMIT || ph + ACPI_SDT_HDR_LEN < ph)
        return AX_AML_E_DSDT;
    const u8 *h = m->map(ph, ACPI_SDT_HDR_LEN, m->ctx);
    if (!h)
        return AX_AML_E_DSDT;
    u32 tl = rd32(h + 4);
    bool ok = h[0] == 'D' && h[1] == 'S' && h[2] == 'D' && h[3] == 'T' && tl >= ACPI_SDT_HDR_LEN && tl <= cap &&
              ph + tl > ph && ph + tl <= ACPI_PHYS_LIMIT;
    if (m->unmap)
        m->unmap(h, ACPI_SDT_HDR_LEN, m->ctx);
    if (!ok)
        return AX_AML_E_DSDT;
    const u8 *t = m->map(ph, tl, m->ctx);
    if (!t)
        return AX_AML_E_DSDT;
    int rc;
    if (rd32(t + 4) != tl)   /* length changed between the two mappings */
        rc = AX_AML_E_DSDT;
    else
        rc = ax_aml_find_s5(t, tl, &i->slp_typa, &i->slp_typb);
    if (m->unmap)
        m->unmap(t, tl, m->ctx);
    return rc;
}

int ax_fadt_load_in(const struct ax_acpi_mem *m, u64 rsdp_phys, struct ax_fadt_info *out)
{
    if (!m || !m->map || !out)
        return AX_FADT_E_ARGS;
    *out = (struct ax_fadt_info){0};
    int err = 0;
    const void *t = ax_acpi_find_table_in(m, rsdp_phys, "FACP", 0, &err);
    if (!t)
        return AX_FADT_E_NOFADT;
    struct ax_fadt_info i;
    int rc = ax_fadt_parse(t, ax_acpi_table_len(t), &i);
    ax_acpi_put_table_in(m, t);
    if (rc != AX_FADT_OK)
        return rc;
    i.s5_status = load_s5(m, &i);
    if (i.s5_status != AX_AML_OK)
        i.slp_typa = i.slp_typb = 0;
    *out = i;
    return AX_FADT_OK;
}

#ifndef AX_FADT_NO_KERNEL
#include <ax/boot.h>
/* Same choice as the finder's kernel binding: T005 mapper if linked (weak), else the HHDM. */
extern __typeof__(ax_phys_map_ro) ax_phys_map_ro __attribute__((weak));
extern __typeof__(ax_phys_unmap_ro) ax_phys_unmap_ro __attribute__((weak));

int ax_fadt_load(struct ax_fadt_info *out)
{
    const struct ax_acpi_mem *m = (ax_phys_map_ro && ax_phys_unmap_ro) ? ax_acpi_mmio_mem() : ax_acpi_hhdm_mem();
    return ax_fadt_load_in(m, ax_boot_info()->rsdp_phys, out);
}
#endif
