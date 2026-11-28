/* SPDX-License-Identifier: GPL-3.0-only */
/* acpi_tables.c - the one ACPI table finder. See acpi_tables.h. Written by L01-W03, owner L04. */
#include <ax/boot.h>
#include <ax/printk.h>
#include "acpi_tables.h"

static u32 rd32(const u8 *p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
static u64 rd64(const u8 *p) { return (u64)rd32(p) | ((u64)rd32(p + 4) << 32); }

static u8 sum8(const u8 *p, u32 n)
{
    u8 s = 0;
    while (n--)
        s = (u8)(s + *p++);
    return s;
}

static int sig_eq(const u8 *p, const char *s)
{
    return p[0] == (u8)s[0] && p[1] == (u8)s[1] && p[2] == (u8)s[2] && p[3] == (u8)s[3];
}

/* [phys, phys+len) non-empty, no wrap, below the architectural physical limit. */
static int phys_ok(u64 phys, u64 len)
{
    return len != 0 && phys < ACPI_PHYS_LIMIT && len <= ACPI_PHYS_LIMIT && phys + len <= ACPI_PHYS_LIMIT;
}

static const void *mem_map(const struct ax_acpi_mem *m, u64 phys, u32 len)
{
    return phys_ok(phys, len) ? m->map(phys, len, m->ctx) : 0;
}

static void mem_unmap(const struct ax_acpi_mem *m, const void *p, u32 len)
{
    if (m->unmap)
        m->unmap(p, len, m->ctx);
}

/* Map the whole SDT at phys after validating its header and checksum. `want` (4 chars) restricts
 * the signature when non-NULL. On success returns the mapping, release with mem_unmap(.., *len). */
static u32 max_len(const struct ax_acpi_mem *m)
{
    return m->max_table_len ? m->max_table_len : ACPI_MAX_TABLE_LEN;
}

static const u8 *map_sdt(const struct ax_acpi_mem *m, u64 phys, const char *want, u32 *len_out)
{
    const u8 *h = mem_map(m, phys, ACPI_SDT_HDR_LEN);
    if (!h)
        return 0;
    u32 len = rd32(h + 4);
    int sig_ok = want ? sig_eq(h, want) : 1;
    mem_unmap(m, h, ACPI_SDT_HDR_LEN);
    if (!sig_ok || len < ACPI_SDT_HDR_LEN || len > max_len(m))
        return 0;
    const u8 *t = mem_map(m, phys, len);
    if (!t)
        return 0;
    /* The length is read twice (header mapping, then full mapping) and ax_acpi_put_table unmaps the length it
     * reads from the table. Require both reads to agree so the unmap range is exactly the mapped range. */
    if (rd32(t + 4) != len || sum8(t, len) != 0) {
        mem_unmap(m, t, len);
        return 0;
    }
    *len_out = len;
    return t;
}

/* Like map_sdt with a required signature, but also reports (*named) whether the header carried that
 * signature, so a table that matches by name and fails validation can be told from no match. */
static const u8 *map_sdt_sig(const struct ax_acpi_mem *m, u64 phys, const char *sig, u32 *len_out, int *named)
{
    const u8 *h = mem_map(m, phys, ACPI_SDT_HDR_LEN);
    if (!h)
        return 0;
    int match = sig_eq(h, sig);
    mem_unmap(m, h, ACPI_SDT_HDR_LEN);
    if (!match)
        return 0;
    *named = 1;
    return map_sdt(m, phys, sig, len_out);
}

/* RSDP -> root table (XSDT preferred, RSDT as fallback). Returns the mapped root and entry size. */
static const u8 *map_root(const struct ax_acpi_mem *m, u64 rsdp_phys, u32 *len_out, u32 *esz_out, int *err)
{
    const u8 *r = mem_map(m, rsdp_phys, ACPI_RSDP_V1_LEN);
    if (!r) {
        *err = AX_ACPI_E_MAP;
        return 0;
    }
    int ok = r[0] == 'R' && r[1] == 'S' && r[2] == 'D' && r[3] == ' ' &&
             r[4] == 'P' && r[5] == 'T' && r[6] == 'R' && r[7] == ' ' &&
             sum8(r, ACPI_RSDP_V1_LEN) == 0;
    u8 rev = r[15];
    u64 rsdt = rd32(r + 16);
    mem_unmap(m, r, ACPI_RSDP_V1_LEN);
    if (!ok) {
        *err = AX_ACPI_E_RSDP;
        return 0;
    }

    u64 xsdt = 0;
    if (rev >= 2) {
        const u8 *x = mem_map(m, rsdp_phys, 36);
        if (!x) {
            *err = AX_ACPI_E_MAP;
            return 0;
        }
        u32 xlen = rd32(x + 20);
        xsdt = rd64(x + 24);
        mem_unmap(m, x, 36);
        if (xlen < 36 || xlen > ACPI_RSDP_V2_MAX_LEN) {
            *err = AX_ACPI_E_RSDP;
            return 0;
        }
        x = mem_map(m, rsdp_phys, xlen);
        if (!x) {
            *err = AX_ACPI_E_MAP;
            return 0;
        }
        ok = sum8(x, xlen) == 0;           /* extended checksum covers the whole structure */
        mem_unmap(m, x, xlen);
        if (!ok) {
            *err = AX_ACPI_E_RSDP;
            return 0;
        }
    }

    const u8 *root = 0;
    if (xsdt && (root = map_sdt(m, xsdt, "XSDT", len_out)) != 0) {
        *esz_out = 8;
        return root;
    }
    if (rsdt && (root = map_sdt(m, rsdt, "RSDT", len_out)) != 0) {
        *esz_out = 4;
        return root;
    }
    *err = AX_ACPI_E_NOROOT;
    return 0;
}

const void *ax_acpi_find_table_in(const struct ax_acpi_mem *m, u64 rsdp_phys, const char sig[4], unsigned idx,
                                  int *err)
{
    int e = AX_ACPI_E_ARGS;
    if (!err)
        err = &e;
    *err = AX_ACPI_E_ARGS;
    if (!m || !m->map || !sig)
        return 0;
    if (rsdp_phys == 0) {
        *err = AX_ACPI_E_NORSDP;
        return 0;
    }
    u32 rlen = 0, esz = 0;
    const u8 *root = map_root(m, rsdp_phys, &rlen, &esz, err);
    if (!root)
        return 0;

    u32 n = (rlen - ACPI_SDT_HDR_LEN) / esz;     /* a trailing partial entry is ignored */
    if (n > ACPI_MAX_ROOT_ENTRIES) {
        printk("acpi: root table lists %u entries, only the first %u are searched\n", n, ACPI_MAX_ROOT_ENTRIES);
        n = ACPI_MAX_ROOT_ENTRIES;
    }
    unsigned seen = 0, invalid = 0;
    for (u32 i = 0; i < n; i++) {
        const u8 *p = root + ACPI_SDT_HDR_LEN + (u64)i * esz;
        u64 tp = esz == 8 ? rd64(p) : rd32(p);
        if (tp == 0)
            continue;
        u32 tlen = 0;
        int named = 0;
        const u8 *t = map_sdt_sig(m, tp, sig, &tlen, &named);   /* signature, length and checksum all valid */
        if (!t) {
            invalid += named;                    /* the signature matched but the table did not validate */
            continue;
        }
        if (seen == idx) {
            mem_unmap(m, root, rlen);
            *err = AX_ACPI_OK;
            return t;
        }
        seen++;
        mem_unmap(m, t, tlen);
    }
    mem_unmap(m, root, rlen);
    *err = (seen == 0 && invalid) ? AX_ACPI_E_INVALID : AX_ACPI_E_NOTFOUND;
    return 0;
}

void ax_acpi_put_table_in(const struct ax_acpi_mem *m, const void *table)
{
    if (!m || !table)
        return;
    mem_unmap(m, table, ax_acpi_table_len(table));
}

/* ---- kernel bindings ---- */
/* T005 may not be linked: weak references, decided at run time. */
extern __typeof__(ax_phys_map_ro) ax_phys_map_ro __attribute__((weak));
extern __typeof__(ax_phys_unmap_ro) ax_phys_unmap_ro __attribute__((weak));

static const void *km_map(u64 phys, size_t len, void *ctx) { (void)ctx; return ax_phys_map_ro(phys, len); }
static void km_unmap(const void *v, size_t len, void *ctx) { (void)ctx; ax_phys_unmap_ro(v, len); }
static const struct ax_acpi_mem mmio_mem = { km_map, km_unmap, 0, ACPI_KERNEL_MAX_TABLE_LEN };

/* Under base revision 4 only USABLE-ish and ACPI regions are in the HHDM; plain RESERVED is not.
 * True if [phys, phys+len) lies inside ONE memmap entry that the HHDM covers. A table that straddles
 * two adjacent covered entries (say ACPI_RECLAIMABLE next to ACPI_NVS) is therefore refused: a safe
 * false negative, not a bug. (Same rule as
 * hhdm_covers() in arch_init.c on agent/L04-combo; the finder is meant to hold the only copy.) */
static int hhdm_covers(u64 phys, u64 len)
{
    if (!phys_ok(phys, len))
        return 0;
    size_t n = ax_boot_memmap_count();
    for (size_t i = 0; i < n; i++) {
        const struct ax_memmap_entry *e = ax_boot_memmap_entry(i);
        if (!e || phys < e->base || phys - e->base > e->length || len > e->length - (phys - e->base))
            continue;
        return e->type == AX_MEM_ACPI_RECLAIMABLE || e->type == AX_MEM_ACPI_NVS || e->type == AX_MEM_USABLE ||
               e->type == AX_MEM_BOOTLOADER_RECLAIMABLE || e->type == AX_MEM_KERNEL_AND_MODULES;
    }
    return 0;
}

static const void *hh_map(u64 phys, size_t len, void *ctx)
{
    (void)ctx;
    u64 hhdm = ax_boot_info()->hhdm_offset;
    if (hhdm == 0 || !hhdm_covers(phys, len) || hhdm + phys < hhdm)
        return 0;
    return (const void *)(uintptr)(hhdm + phys);
}
static void hh_unmap(const void *v, size_t len, void *ctx) { (void)v; (void)len; (void)ctx; }
static const struct ax_acpi_mem hhdm_mem = { hh_map, hh_unmap, 0, ACPI_KERNEL_MAX_TABLE_LEN };

const struct ax_acpi_mem *ax_acpi_mmio_mem(void) { return &mmio_mem; }
const struct ax_acpi_mem *ax_acpi_hhdm_mem(void) { return &hhdm_mem; }

static const struct ax_acpi_mem *kernel_mem(void)
{
    return (ax_phys_map_ro && ax_phys_unmap_ro) ? &mmio_mem : &hhdm_mem;
}

const void *ax_acpi_find_table_err(const char sig[4], unsigned idx, int *err)
{
    return ax_acpi_find_table_in(kernel_mem(), ax_boot_info()->rsdp_phys, sig, idx, err);
}

const void *ax_acpi_find_table(const char sig[4], unsigned idx)
{
    int e = 0;
    const void *t = ax_acpi_find_table_err(sig, idx, &e);
    if (!t && e != AX_ACPI_E_NOTFOUND) {          /* NOTFOUND is the normal end of an idx loop */
        char s[5] = { sig ? sig[0] : '?', sig ? sig[1] : '?', sig ? sig[2] : '?', sig ? sig[3] : '?', 0 };
        const char *why = e == AX_ACPI_E_NORSDP ? "no RSDP from the bootloader" :
                          e == AX_ACPI_E_MAP    ? "RSDP or root table not mappable (HHDM does not cover it, no mapper)" :
                          e == AX_ACPI_E_RSDP   ? "RSDP signature, checksum or length bad" :
                          e == AX_ACPI_E_NOROOT ? "no valid XSDT or RSDT" :
                          e == AX_ACPI_E_INVALID ? "table present but invalid or unmappable" : "bad argument";
        printk("acpi: table %s idx %u: %s\n", s, idx, why);
    }
    return t;
}

void ax_acpi_put_table(const void *table)
{
    ax_acpi_put_table_in(kernel_mem(), table);
}
