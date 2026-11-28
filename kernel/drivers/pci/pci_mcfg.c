/* SPDX-License-Identifier: GPL-3.0-only */
/* pci_mcfg.c - ACPI MCFG discovery for PCIe ECAM (T022, L01-W03).
 *
 * RSDP (rev 0/1: RSDT with 32-bit entries, rev >= 2: XSDT with 64-bit entries) ->
 * root table -> every table with signature "MCFG" -> allocation entries.
 * Nothing the firmware says is trusted: each table is first mapped by its fixed
 * header only, its length is range checked, then it is mapped in full and its
 * checksum verified. Entry counts are derived from the validated length and capped.
 * All multi-byte fields are read bytewise (tables are not guaranteed aligned).
 * Mappings are released before returning. */
#include <ax/types.h>
#include <ax/printk.h>
#include "pci_ecam.h"

#define RSDP_V1_LEN      20u
#define RSDP_V2_MIN_LEN  36u
#define RSDP_MAX_LEN     4096u
#define SDT_HDR_LEN      36u
#define SDT_MAX_LEN      (1u << 20)     /* no sane ACPI table is bigger */
#define SDT_MAX_ENTRIES  256u           /* root table entries examined */
#define MCFG_HDR_LEN     44u            /* SDT header + 8 reserved bytes */
#define MCFG_ENTRY_LEN   16u
#define PHYS_LIMIT       (1ull << 52)   /* architectural max physical address */

static struct ax_mcfg_region g_regions[AX_MCFG_MAX_REGIONS];
static int g_nregions;

static u16 rd16(const u8 *p) { return (u16)(p[0] | (p[1] << 8)); }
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

/* [phys, phys+len) must be non-empty, not wrap, and sit below the physical limit. */
static int phys_ok(u64 phys, u64 len)
{
    return len != 0 && phys < PHYS_LIMIT && len <= PHYS_LIMIT && phys + len <= PHYS_LIMIT;
}

/* Map a whole SDT after validating its header. On success returns the mapping
 * (length in *len_out, to be released with ax_phys_unmap_ro(ret, *len_out)); NULL if the table is
 * unmappable or malformed. If `want` is non-NULL the signature must match it. */
static const u8 *map_sdt(u64 phys, const char *want, u32 *len_out)
{
    if (!phys_ok(phys, SDT_HDR_LEN))
        return 0;
    const u8 *h = ax_phys_map_ro(phys, SDT_HDR_LEN);
    if (!h)
        return 0;
    u32 len = rd32(h + 4);
    int sig_ok = want ? sig_eq(h, want) : 1;
    ax_phys_unmap_ro(h, SDT_HDR_LEN);
    if (!sig_ok || len < SDT_HDR_LEN || len > SDT_MAX_LEN || !phys_ok(phys, len))
        return 0;
    const u8 *t = ax_phys_map_ro(phys, len);
    if (!t)
        return 0;
    if (sum8(t, len) != 0) {
        ax_phys_unmap_ro(t, len);
        return 0;
    }
    *len_out = len;
    return t;
}

static void add_region(u64 base, u16 seg, u8 start, u8 end)
{
    if (start > end || base == 0 || (base & 0xfffffull) != 0) {
        printk("mcfg: skip malformed entry base=%llx seg=%u bus=%u-%u\n",
               (unsigned long long)base, seg, start, end);
        return;
    }
    /* Overflow-safe: reject the base first. With base < 2^52 and end <= 255, (end + 1) << 20 is at
     * most 2^28, so neither sum below can wrap. (A base near 2^64 used to wrap and make bus 1 map
     * physical address 0; found by L01-W12.) */
    if (base >= PHYS_LIMIT || base + ((u64)(end + 1) << 20) > PHYS_LIMIT) {
        printk("mcfg: skip entry beyond physical limit base=%llx bus=%u-%u\n",
               (unsigned long long)base, start, end);
        return;
    }
    for (int i = 0; i < g_nregions; i++) {
        const struct ax_mcfg_region *r = &g_regions[i];
        if (r->seg == seg && start <= r->end_bus && end >= r->start_bus) {
            printk("mcfg: skip entry overlapping region %d (seg %u)\n", i, seg);
            return;
        }
    }
    if (g_nregions >= AX_MCFG_MAX_REGIONS) {
        printk("mcfg: region table full (%d), entry dropped\n", AX_MCFG_MAX_REGIONS);
        return;
    }
    g_regions[g_nregions].base = base;
    g_regions[g_nregions].seg = seg;
    g_regions[g_nregions].start_bus = start;
    g_regions[g_nregions].end_bus = end;
    g_nregions++;
}

static void parse_mcfg(const u8 *t, u32 len)
{
    if (len < MCFG_HDR_LEN)
        return;
    u32 n = (len - MCFG_HDR_LEN) / MCFG_ENTRY_LEN;   /* a trailing partial entry is ignored */
    for (u32 i = 0; i < n; i++) {
        const u8 *e = t + MCFG_HDR_LEN + (u64)i * MCFG_ENTRY_LEN;
        add_region(rd64(e), rd16(e + 8), e[10], e[11]);
    }
}

int ax_mcfg_init(u64 rsdp_phys)
{
    g_nregions = 0;
    if (rsdp_phys == 0)
        return AX_MCFG_E_NORSDP;
    if (!phys_ok(rsdp_phys, RSDP_V1_LEN))
        return AX_MCFG_E_RSDP;

    const u8 *r = ax_phys_map_ro(rsdp_phys, RSDP_V1_LEN);
    if (!r)
        return AX_MCFG_E_MAP;
    u8 rev = r[15];
    u64 rsdt = rd32(r + 16);
    int ok = r[0] == 'R' && r[1] == 'S' && r[2] == 'D' && r[3] == ' ' &&
             r[4] == 'P' && r[5] == 'T' && r[6] == 'R' && r[7] == ' ' &&
             sum8(r, RSDP_V1_LEN) == 0;
    ax_phys_unmap_ro(r, RSDP_V1_LEN);
    if (!ok)
        return AX_MCFG_E_RSDP;

    u64 xsdt = 0;
    if (rev >= 2) {
        if (!phys_ok(rsdp_phys, RSDP_V2_MIN_LEN))
            return AX_MCFG_E_RSDP;
        const u8 *x = ax_phys_map_ro(rsdp_phys, RSDP_V2_MIN_LEN);
        if (!x)
            return AX_MCFG_E_MAP;
        u32 xlen = rd32(x + 20);
        xsdt = rd64(x + 24);
        ax_phys_unmap_ro(x, RSDP_V2_MIN_LEN);
        if (xlen < RSDP_V2_MIN_LEN || xlen > RSDP_MAX_LEN || !phys_ok(rsdp_phys, xlen))
            return AX_MCFG_E_RSDP;
        x = ax_phys_map_ro(rsdp_phys, xlen);
        if (!x)
            return AX_MCFG_E_MAP;
        ok = sum8(x, xlen) == 0;           /* extended checksum covers the whole structure */
        ax_phys_unmap_ro(x, xlen);
        if (!ok)
            return AX_MCFG_E_RSDP;
    }

    /* rev >= 2 prefers the XSDT; fall back to the RSDT if the XSDT is absent or bad. */
    const u8 *root = 0;
    u32 rlen = 0;
    u32 esz = 8;
    if (xsdt)
        root = map_sdt(xsdt, "XSDT", &rlen);
    if (!root && rsdt) {
        esz = 4;
        root = map_sdt(rsdt, "RSDT", &rlen);
    }
    if (!root)
        return AX_MCFG_E_NOROOT;

    u32 n = (rlen - SDT_HDR_LEN) / esz;
    if (n > SDT_MAX_ENTRIES)
        n = SDT_MAX_ENTRIES;
    for (u32 i = 0; i < n; i++) {
        const u8 *p = root + SDT_HDR_LEN + (u64)i * esz;
        u64 tp = esz == 8 ? rd64(p) : rd32(p);
        if (tp == 0)
            continue;
        u32 tlen = 0;
        const u8 *t = map_sdt(tp, "MCFG", &tlen);
        if (!t)
            continue;
        parse_mcfg(t, tlen);
        ax_phys_unmap_ro(t, tlen);
    }
    ax_phys_unmap_ro(root, rlen);

    if (g_nregions == 0)
        return AX_MCFG_E_NOMCFG;
    return g_nregions;
}

int ax_mcfg_count(void) { return g_nregions; }

const struct ax_mcfg_region *ax_mcfg_region(int i)
{
    return (i >= 0 && i < g_nregions) ? &g_regions[i] : 0;
}

int ax_mcfg_find(u16 seg, u8 bus)
{
    for (int i = 0; i < g_nregions; i++)
        if (g_regions[i].seg == seg && bus >= g_regions[i].start_bus && bus <= g_regions[i].end_bus)
            return i;
    return -1;
}
