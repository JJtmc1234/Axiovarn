/* SPDX-License-Identifier: GPL-3.0-only */
/* pci_bar.c - PCI BAR probing, assignment and mapping (T022, L01-W05).
 *
 * All config accesses are true width (never read-modify-write of the Command/Status dword:
 * Status has write-1-to-clear bits). Memory and I/O decode are disabled in Command for the
 * duration of a probe or assignment and the original Command value is restored afterwards.
 *
 * Conventions:
 *  - bar[i].type == AX_PCI_BAR_NONE and size == 0: unimplemented, or the upper half of a
 *    64-bit BAR in slot i-1.
 *  - bar[i].base == 0 on an implemented BAR means "firmware left it unassigned".
 *  - Return values: probe_bars 0 or -1 (bad args); assign_bars the number of BARs assigned (0 is
 *    fine) or -1 if any BAR could not be placed (that BAR stays unassigned, window untouched for it). */
#include <ax/pci.h>
#if __has_include(<ax/mmio.h>)
#include <ax/mmio.h>
#else
/* TEMPORARY fallback until T005's ax/mmio.h (L04, agent/L04-W06-mm) is on main. Same signature;
 * delete this block once the header exists everywhere. */
#include <stddef.h>
#include <stdint.h>
void *ax_mmio_map(uint64_t phys, size_t len);
#endif
#include <ax/printk.h>
#include <ax/types.h>

#define BAR_E_INVAL   (-1)
#define BAR_E_NOSPACE (-2) /* internal; ax_pci_assign_bars reports -1 per L01 */
#define BAR_E_VERIFY  (-3)

#define CFG_COMMAND   0x04
#define CFG_BAR0      0x10
#define CFG_ROM_T0    0x30
#define CFG_ROM_T1    0x38
#define CMD_IO        0x0001u
#define CMD_MEM       0x0002u
#define ROM_ADDR_MASK 0xFFFFF800u
#define ROM_ENABLE    0x1u

/* Write back a saved BAR dword after a failed assignment and check it stuck. A BAR that will not
 * take its original value may still claim the failed range: log it, one line, never silent. */
static void restore_reg(struct ax_pci_addr a, u16 off, u32 orig)
{
    u32 got;
    ax_pci_write32(a, off, orig);
    got = ax_pci_read32(a, off);
    if (got != orig)
        printk("pci %04x:%02x:%02x.%x: BAR at 0x%02x stuck after failed assign (want %08x got %08x)\n",
               (u32)a.seg, (u32)a.bus, (u32)a.dev, (u32)a.fn, (u32)off, orig, got);
}

static bool is_pow2(u64 x) { return x && !(x & (x - 1)); }

static int bar_count(const struct ax_pci_dev *d)
{
    switch (d->header_type & 0x7f) {
    case 0: return 6;
    case 1: return 2;
    default: return 0; /* CardBus and unknown header types: not handled */
    }
}

static u16 decode_off(struct ax_pci_addr a)
{
    u16 cmd = ax_pci_read16(a, CFG_COMMAND);
    ax_pci_write16(a, CFG_COMMAND, (u16)(cmd & ~(CMD_IO | CMD_MEM)));
    return cmd;
}

/* Size one 32-bit register by writing all-ones and restoring the original value. */
static u32 size_reg(struct ax_pci_addr a, u16 off, u32 *orig)
{
    u32 o = ax_pci_read32(a, off), v;
    ax_pci_write32(a, off, 0xFFFFFFFFu);
    v = ax_pci_read32(a, off);
    ax_pci_write32(a, off, o);
    *orig = o;
    return v;
}

int ax_pci_probe_bars(struct ax_pci_dev *d)
{
    struct ax_pci_addr a;
    u16 cmd;
    int n, i;

    if (!d)
        return BAR_E_INVAL;
    a = d->addr;
    n = bar_count(d);
    for (i = 0; i < 6; i++) { /* field by field: a struct copy may become a memset call */
        d->bar[i].base = 0;
        d->bar[i].size = 0;
        d->bar[i].type = AX_PCI_BAR_NONE;
        d->bar[i].prefetchable = false;
    }

    cmd = decode_off(a);
    for (i = 0; i < n; i++) {
        u16 off = (u16)(CFG_BAR0 + 4 * i);
        u32 orig, v = size_reg(a, off, &orig);

        if (v == 0 || v == 0xFFFFFFFFu)
            continue; /* unimplemented (or device absent: all ones) */

        if (v & 1u) { /* I/O space. Bit 1 is reserved. */
            u32 mask = v & ~3u;
            u32 size;
            if (!(mask & 0xFFFF0000u))
                mask |= 0xFFFF0000u; /* legacy 16-bit I/O BAR: upper bits not implemented */
            size = ~mask + 1u;
            if (!is_pow2(size))
                continue; /* hardwired/garbage mask */
            d->bar[i].type = AX_PCI_BAR_IO;
            d->bar[i].base = orig & ~3u;
            d->bar[i].size = size;
            continue;
        }

        {
            u32 mtype = (v >> 1) & 3u;
            bool pref = (v >> 3) & 1u;
            u32 mask = v & ~0xFu;

            if (mtype == 3u)
                continue; /* reserved encoding */
            if (mtype == 2u) { /* 64-bit: consumes slot i+1 */
                u32 ohi, vhi;
                u64 mask64, size;
                if (i + 1 >= n)
                    continue; /* malformed: 64-bit BAR in the last slot */
                vhi = size_reg(a, (u16)(off + 4), &ohi);
                mask64 = ((u64)vhi << 32) | mask;
                size = ~mask64 + 1u;
                if (!is_pow2(size)) { /* includes a hardwired-zero upper dword */
                    i++; /* both slots dead */
                    continue;
                }
                d->bar[i].type = AX_PCI_BAR_MEM64;
                d->bar[i].prefetchable = pref;
                d->bar[i].base = ((u64)ohi << 32) | (orig & ~0xFu);
                d->bar[i].size = size;
                i++; /* upper half stays NONE/0 */
                continue;
            }
            if (!is_pow2((u32)(~mask + 1u)))
                continue; /* 0 (4 GiB, not representable) or a non-contiguous mask */
            d->bar[i].type = AX_PCI_BAR_MEM32; /* mtype 1 (below 1 MiB) is treated as MEM32 */
            d->bar[i].prefetchable = pref;
            d->bar[i].base = orig & ~0xFu;
            d->bar[i].size = ~mask + 1u;
        }
    }
    ax_pci_write16(a, CFG_COMMAND, cmd);
    return 0;
}

/* Expansion ROM BAR, kept out of bar[] on purpose (different layout, enable bit in bit 0).
 * Declared in ax/pci.h. */
int ax_pci_probe_rom(const struct ax_pci_dev *d, u64 *base, u64 *size)
{
    struct ax_pci_addr a;
    u16 off, cmd;
    u32 orig, v;

    if (!d || !base || !size)
        return BAR_E_INVAL;
    switch (d->header_type & 0x7f) {
    case 0: off = CFG_ROM_T0; break;
    case 1: off = CFG_ROM_T1; break;
    default: return BAR_E_INVAL;
    }
    a = d->addr;
    cmd = decode_off(a);
    orig = ax_pci_read32(a, off);
    /* Write address bits only, enable bit clear, so the ROM never decodes during the probe. */
    ax_pci_write32(a, off, ROM_ADDR_MASK);
    v = ax_pci_read32(a, off) & ROM_ADDR_MASK;
    ax_pci_write32(a, off, orig & ~ROM_ENABLE);
    ax_pci_write32(a, off, orig); /* restore, including the enable bit */
    ax_pci_write16(a, CFG_COMMAND, cmd);
    *base = orig & ROM_ADDR_MASK;
    *size = v ? (u64)(~v + 1u) : 0;
    return 0;
}

/* Carve [*cur, *cur+size) aligned to size out of a window. Cursor moves only on success. */
static int win_alloc(u64 *cur, u64 limit, u64 size, bool below4g, u64 *out)
{
    u64 base = (*cur + size - 1) & ~(size - 1);
    if (base < *cur || base + size < base)
        return BAR_E_NOSPACE;
    if (base + size > limit || (below4g && base + size > 0x100000000ull))
        return BAR_E_NOSPACE;
    *cur = base + size;
    *out = base;
    return 0;
}

/* Window policy (L01): prefetchable BARs try pmem then mem; 64-bit non-prefetchable BARs try
 * mem then pmem; 32-bit non-prefetchable BARs use mem only. 32-bit BARs must end below 4 GiB. */
static int alloc_mem(struct ax_pci_window *w, const struct ax_pci_bar *b, u64 *base, u64 **cur_used, u64 *saved)
{
    bool is64 = b->type == AX_PCI_BAR_MEM64;
    u64 *cur[2];
    u64 lim[2];
    int n = 0, k, err = BAR_E_NOSPACE;

    if (b->prefetchable) {
        cur[n] = &w->pmem_base; lim[n++] = w->pmem_limit;
        cur[n] = &w->mem_base;  lim[n++] = w->mem_limit;
    } else {
        cur[n] = &w->mem_base;  lim[n++] = w->mem_limit;
        if (is64) { cur[n] = &w->pmem_base; lim[n++] = w->pmem_limit; }
    }
    for (k = 0; k < n; k++) {
        *saved = *cur[k];
        err = win_alloc(cur[k], lim[k], b->size, !is64, base);
        if (!err) {
            *cur_used = cur[k];
            return 0;
        }
    }
    return err;
}

int ax_pci_assign_bars(struct ax_pci_dev *d, struct ax_pci_window *w)
{
    struct ax_pci_addr a;
    u16 cmd;
    int n, i, assigned = 0;
    bool failed = false;

    if (!d || !w)
        return BAR_E_INVAL;
    a = d->addr;
    n = bar_count(d);
    cmd = decode_off(a);

    for (i = 0; i < n; i++) {
        struct ax_pci_bar *b = &d->bar[i];
        u16 off = (u16)(CFG_BAR0 + 4 * i);
        u64 base = 0, saved = 0, *cur = NULL;
        u32 orig_lo = 0, orig_hi = 0;
        bool ok, wrote = false, is64 = b->type == AX_PCI_BAR_MEM64;

        if (b->type == AX_PCI_BAR_NONE || b->size == 0 || b->base != 0)
            continue;
        if (!is_pow2(b->size)) {
            failed = true;
            continue;
        }
        if (b->type == AX_PCI_BAR_IO) {
            cur = &w->io_base;
            saved = *cur;
            ok = !win_alloc(cur, w->io_limit, b->size, true, &base) && base + b->size <= 0x10000ull;
            if (!ok) {
                *cur = saved; /* x86 port space is 64 KiB */
            } else {
                orig_lo = ax_pci_read32(a, off);
                wrote = true;
                ax_pci_write32(a, off, (u32)base | 1u);
                ok = (ax_pci_read32(a, off) & ~3u) == (u32)base;
            }
        } else {
            ok = !alloc_mem(w, b, &base, &cur, &saved);
            if (ok) {
                orig_lo = ax_pci_read32(a, off);
                wrote = true;
                if (is64)
                    orig_hi = ax_pci_read32(a, (u16)(off + 4));
                ax_pci_write32(a, off, (u32)base | (orig_lo & 0xFu)); /* type/prefetch bits are read-only */
                if (is64)
                    ax_pci_write32(a, (u16)(off + 4), (u32)(base >> 32));
                ok = (ax_pci_read32(a, off) & ~0xFu) == ((u32)base & ~0xFu) &&
                     (!is64 || ax_pci_read32(a, (u16)(off + 4)) == (u32)(base >> 32));
            }
        }
        if (ok) {
            b->base = base;
            assigned++;
        } else {
            if (cur)
                *cur = saved; /* window unchanged, BAR left unassigned */
            if (wrote) { /* undo the register write so the BAR cannot claim a range we consider free */
                restore_reg(a, off, orig_lo);
                if (is64)
                    restore_reg(a, (u16)(off + 4), orig_hi);
            }
            failed = true;
        }
        if (b->type == AX_PCI_BAR_MEM64)
            i++; /* skip upper half slot */
    }
    ax_pci_write16(a, CFG_COMMAND, cmd);
    return failed ? -1 : assigned;
}

void *ax_pci_map_bar(const struct ax_pci_dev *d, int bar)
{
    const struct ax_pci_bar *b;

    if (!d || bar < 0 || bar >= 6)
        return NULL;
    b = &d->bar[bar];
    if ((b->type != AX_PCI_BAR_MEM32 && b->type != AX_PCI_BAR_MEM64) || b->size == 0 || b->base == 0)
        return NULL; /* I/O BARs are port space, not mappable */
    return ax_mmio_map(b->base, (size_t)b->size);
}
