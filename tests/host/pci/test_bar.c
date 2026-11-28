/* SPDX-License-Identifier: MIT */
/* test_bar.c - host test of kernel/drivers/pci/pci_bar.c (L01-W05).
 * MOCK: runs against a tiny in-file config-space model (real BAR sizing semantics, W1C Status),
 * and a mock ax_mmio_map (signature from L04 agent/L04-W06-mm 0314d5a, not on main yet).
 * W08's fake bus can replace the model below; this file is deliberately self-contained. */
/* AXSRC: kernel/drivers/pci/pci_bar.c */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ax/pci.h>
#include <stddef.h>
#include <stdint.h>
void *ax_mmio_map(uint64_t phys, size_t len);   /* MOCK below; real one is L04's, not on main yet */
void ax_mmio_unmap(void *virt, size_t len);


/* MOCK printk: captures the line count and last line so tests can assert that a stuck BAR is logged. */
#include <stdarg.h>
int mock_printk_lines; char mock_printk_last[256];
void printk(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt); vsnprintf(mock_printk_last, sizeof mock_printk_last, fmt, ap); va_end(ap);
    mock_printk_lines++;
}

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

/* Model: one function, 256-byte config space; BAR writable-bit masks per dword. */
static u32 cfg[64];
static u32 bar_mask[64];   /* writable bits per dword (BARs, ROM) */
static int decode_bad;     /* a BAR was written while IO/MEM decode was on */
static int bad_width;      /* Command/Status touched with a non-16-bit access */
static int status_touch;   /* Status upper half written */
static int corrupt_arm;    /* 1: next BAR write sticks corrupted, then BAR writes are dropped (stuck BAR) */

static u32 mread(void *c, struct ax_pci_addr a, u16 off, u8 w)
{
    (void)c; (void)a;
    u32 v = cfg[off / 4] >> ((off & 3) * 8);
    return w == 4 ? v : w == 2 ? (v & 0xFFFF) : (v & 0xFF);
}
static void mwrite(void *c, struct ax_pci_addr a, u16 off, u8 w, u32 val)
{
    (void)c; (void)a;
    u16 d = off / 4;
    if (d == 1) { /* Command (low 16) / Status (high 16, W1C) */
        if (w != 2 || off != 4) { bad_width++; if (off >= 6) status_touch++; }
        cfg[1] = (cfg[1] & 0xFFFF0000u) | (val & 0xFFFF);
        return;
    }
    if (bar_mask[d] && corrupt_arm == 2) return; /* stuck */
    if (bar_mask[d] && corrupt_arm == 1) { cfg[d] = val ^ 0x1000; corrupt_arm = 2; return; }
    if (bar_mask[d]) {
        if (w != 4) bad_width++;
        if (cfg[1] & 3u && d != 12 && d != 14) decode_bad++;
        if (d == 12 || d == 14) { if (cfg[1] & 3u) decode_bad++; }
        cfg[d] = (cfg[d] & ~bar_mask[d]) | (val & bar_mask[d]);
    }
}
u8 ax_pci_read8(struct ax_pci_addr a, u16 o)   { return (u8)mread(0, a, o, 1); }
u16 ax_pci_read16(struct ax_pci_addr a, u16 o) { return (u16)mread(0, a, o, 2); }
u32 ax_pci_read32(struct ax_pci_addr a, u16 o) { return mread(0, a, o, 4); }
void ax_pci_write8(struct ax_pci_addr a, u16 o, u8 v)   { mwrite(0, a, o, 1, v); }
void ax_pci_write16(struct ax_pci_addr a, u16 o, u16 v) { mwrite(0, a, o, 2, v); }
void ax_pci_write32(struct ax_pci_addr a, u16 o, u32 v) { mwrite(0, a, o, 4, v); }

static u64 map_phys, map_len; static int map_calls;
void *ax_mmio_map(uint64_t phys, size_t len) { map_phys = phys; map_len = len; map_calls++; return (void *)0x1000; }
void ax_mmio_unmap(void *v, size_t l) { (void)v; (void)l; }

static void reset(u8 hdr)
{
    memset(cfg, 0, sizeof cfg); memset(bar_mask, 0, sizeof bar_mask);
    decode_bad = bad_width = status_touch = 0;
    cfg[1] = 0x0003u | (0x8000u << 16); /* IO+MEM decode on; Status has detected-parity bit set */
    cfg[3] = (u32)hdr << 16;
}
static void def_bar(int slot, u32 flags, u64 size, int is64)
{
    u32 m = ~(u32)(size - 1);
    if (is64) { bar_mask[4 + slot] = m & ~0xFu; bar_mask[5 + slot] = (u32)(~(size - 1) >> 32); cfg[4 + slot] = flags; }
    else if (flags & 1) { bar_mask[4 + slot] = m & ~3u; cfg[4 + slot] = flags; }
    else { bar_mask[4 + slot] = m & ~0xFu; cfg[4 + slot] = flags; }
}

int main(void)
{
    struct ax_pci_dev d; memset(&d, 0, sizeof d);
    puts("test_bar: MOCK (in-file config model + mock ax_mmio_map)");

    /* header type 0: IO 32B, MEM32 4K (preset base), MEM32 pref 64K, MEM64 pref 1G (slots 3-4), slot 5 absent */
    reset(0); d.header_type = 0;
    def_bar(0, 0x1u, 32, 0); cfg[4] |= 0xC000;
    def_bar(1, 0x0u, 4096, 0); cfg[5] = 0xFE001000u;
    def_bar(2, 0x8u, 65536, 0);
    def_bar(3, 0xCu, 1ull << 30, 1);
    u16 cmd_before = (u16)cfg[1];
    CHECK(ax_pci_probe_bars(&d) == 0);
    CHECK(d.bar[0].type == AX_PCI_BAR_IO && d.bar[0].size == 32 && d.bar[0].base == 0xC000);
    CHECK(d.bar[1].type == AX_PCI_BAR_MEM32 && d.bar[1].size == 4096 && !d.bar[1].prefetchable && d.bar[1].base == 0xFE001000u);
    CHECK(d.bar[2].type == AX_PCI_BAR_MEM32 && d.bar[2].prefetchable && d.bar[2].size == 65536);
    CHECK(d.bar[3].type == AX_PCI_BAR_MEM64 && d.bar[3].prefetchable && d.bar[3].size == (1ull << 30));
    CHECK(d.bar[4].type == AX_PCI_BAR_NONE && d.bar[4].size == 0); /* upper half */
    CHECK(d.bar[5].type == AX_PCI_BAR_NONE && d.bar[5].size == 0);
    CHECK((u16)cfg[1] == cmd_before);            /* Command restored */
    CHECK((cfg[1] >> 16) == 0x8000u);            /* Status untouched */
    CHECK(decode_bad == 0 && bad_width == 0 && status_touch == 0);
    CHECK(cfg[4] == (0x1u | 0xC000) && cfg[5] == 0xFE001000u); /* BARs restored */

    /* 64-bit BAR above 4G with preset base, size > 4G */
    reset(0); d.header_type = 0;
    def_bar(0, 0x4u, 1ull << 33, 1); cfg[4] |= 0x00000000; cfg[5] = 0x2;
    CHECK(ax_pci_probe_bars(&d) == 0);
    CHECK(d.bar[0].type == AX_PCI_BAR_MEM64 && d.bar[0].size == (1ull << 33) && d.bar[0].base == (2ull << 32));
    CHECK(cfg[5] == 2);

    /* header type 1: only 2 BARs; slots 2.. must not be probed even if they look writable */
    reset(1);
    d.header_type = 1;
    def_bar(0, 0x0u, 256, 0); bar_mask[6] = 0xFFFFFFFFu; /* garbage that must be ignored */
    CHECK(ax_pci_probe_bars(&d) == 0);
    CHECK(d.bar[0].type == AX_PCI_BAR_MEM32 && d.bar[0].size == 256);
    CHECK(d.bar[2].type == AX_PCI_BAR_NONE && d.bar[3].type == AX_PCI_BAR_NONE);
    CHECK(cfg[6] == 0);

    /* 64-bit BAR in the last slot is malformed -> ignored */
    reset(0); d.header_type = 0;
    bar_mask[9] = 0xFFFFF000u; cfg[9] = 0x4u; /* slot 5, type 64-bit */
    CHECK(ax_pci_probe_bars(&d) == 0);
    CHECK(d.bar[5].type == AX_PCI_BAR_NONE);

    /* ROM BAR (type 0, offset 0x30 = dword 12), 32 KiB, enabled */
    reset(0); d.header_type = 0;
    bar_mask[12] = 0xFFFF8001u; cfg[12] = 0xFD000001u;
    u64 rb = 0, rs = 0;
    CHECK(ax_pci_probe_rom(&d, &rb, &rs) == 0);
    CHECK(rs == 0x8000 && rb == 0xFD000000u && cfg[12] == 0xFD000001u && decode_bad == 0);

    /* assignment: unassigned BARs, alignment = size, exhaustion */
    reset(0); d.header_type = 0;
    def_bar(0, 0x1u, 64, 0);
    def_bar(1, 0x0u, 4096, 0);
    def_bar(2, 0x8u, 0x10000, 0);
    def_bar(3, 0xCu, 1ull << 20, 1);
    CHECK(ax_pci_probe_bars(&d) == 0);
    struct ax_pci_window w = { 0x1010, 0x2000, 0x80000000u, 0x80100000u, 0x100000000ull, 0x200000000ull };
    int r = ax_pci_assign_bars(&d, &w);
    CHECK(r == 4);
    CHECK(d.bar[0].base == 0x1040 && (d.bar[0].base % 64) == 0);
    CHECK(d.bar[1].base == 0x80000000u && d.bar[1].base % 4096 == 0);
    CHECK(d.bar[2].base == 0x80010000u); /* 32-bit pref: pmem is above 4G, so falls back to mem */
    CHECK(d.bar[3].base >= 0x100000000ull && d.bar[3].base % (1u << 20) == 0);
    CHECK(cfg[4] == (0x1040u | 1) && (cfg[5] & ~0xFu) == 0x80000000u);
    CHECK((cfg[6] & ~0xFu) == (u32)d.bar[2].base && cfg[6] == ((u32)d.bar[2].base | 0x8));
    CHECK(cfg[8] == 1 && (cfg[7] & ~0xFu) == (u32)d.bar[3].base && (cfg[7] & 0xF) == 0xC);
    CHECK(w.io_base == 0x1080 && w.mem_base == 0x80020000u && w.pmem_base == 0x100100000ull);
    CHECK(cfg[1] == (0x0003u | (0x8000u << 16)) && decode_bad == 0 && bad_width == 0);

    /* no fit: -1, BAR stays unassigned, window unchanged; other BARs still assigned */
    reset(0); d.header_type = 0;
    def_bar(0, 0x0u, 0x100000, 0);   /* 1 MiB, window too small */
    def_bar(1, 0x0u, 4096, 0);
    CHECK(ax_pci_probe_bars(&d) == 0);
    struct ax_pci_window w2 = { 0, 0, 0x90000000u, 0x90010000u, 0, 0 };
    r = ax_pci_assign_bars(&d, &w2);
    CHECK(r == -1);
    CHECK(d.bar[0].base == 0 && d.bar[1].base == 0x90000000u);
    CHECK(w2.mem_base == 0x90001000u);

    /* 32-bit BAR must not land above 4 GiB */
    reset(0); d.header_type = 0;
    def_bar(0, 0x0u, 4096, 0);
    CHECK(ax_pci_probe_bars(&d) == 0);
    struct ax_pci_window w3 = { 0, 0, 0x100000000ull, 0x200000000ull, 0, 0 };
    u64 save = w3.mem_base;
    CHECK(ax_pci_assign_bars(&d, &w3) == -1 && d.bar[0].base == 0 && w3.mem_base == save);

    /* 64-bit BARs up to and across the 4 GiB line (aligned power-of-two ranges cannot straddle it) */
    reset(0); d.header_type = 0;
    def_bar(0, 0xCu, 1ull << 30, 1); def_bar(2, 0xCu, 1ull << 30, 1);
    CHECK(ax_pci_probe_bars(&d) == 0);
    struct ax_pci_window w4 = { 0, 0, 0xC0000000u, 0x140000000ull, 0, 0 };
    CHECK(ax_pci_assign_bars(&d, &w4) == 2);
    CHECK(d.bar[0].base == 0xC0000000u && cfg[5] == 0 && (cfg[4] & ~0xFu) == 0xC0000000u);
    CHECK(d.bar[2].base == 0x100000000ull && cfg[7] == 1 && (cfg[6] & ~0xFu) == 0);

    /* MEM32 may end exactly at 4 GiB but not above */
    reset(0); d.header_type = 0;
    def_bar(0, 0x0u, 4096, 0);
    CHECK(ax_pci_probe_bars(&d) == 0);
    struct ax_pci_window w5 = { 0, 0, 0xFFFFF000u, 0x200000000ull, 0, 0 };
    CHECK(ax_pci_assign_bars(&d, &w5) == 1 && d.bar[0].base == 0xFFFFF000u);
    d.bar[0].base = 0;
    struct ax_pci_window w6 = { 0, 0, 0xFFFFF001u, 0x200000000ull, 0, 0 };
    CHECK(ax_pci_assign_bars(&d, &w6) == -1 && d.bar[0].base == 0 && w6.mem_base == 0xFFFFF001u);

    /* I/O window past 0x10000 */
    reset(0); d.header_type = 0;
    def_bar(0, 0x1u, 32, 0);
    CHECK(ax_pci_probe_bars(&d) == 0);
    struct ax_pci_window w7 = { 0xFFE0, 0x20000, 0, 0, 0, 0 };
    CHECK(ax_pci_assign_bars(&d, &w7) == 1 && d.bar[0].base == 0xFFE0);
    d.bar[0].base = 0;
    struct ax_pci_window w8 = { 0xFFF0, 0x20000, 0, 0, 0, 0 };
    CHECK(ax_pci_assign_bars(&d, &w8) == -1 && d.bar[0].base == 0 && w8.io_base == 0xFFF0);

    /* 64-bit BAR whose upper dword is hardwired to 0: size is not a power of two, both slots ignored */
    reset(0); d.header_type = 0;
    bar_mask[4] = 0xFFF00000u; cfg[4] = 0xC;
    CHECK(ax_pci_probe_bars(&d) == 0);
    CHECK(d.bar[0].type == AX_PCI_BAR_NONE && d.bar[0].size == 0 && d.bar[1].type == AX_PCI_BAR_NONE);
    CHECK(cfg[4] == 0xC && cfg[5] == 0);

    /* verify failure on a MEM64 BAR must restore both dwords (no stale claim on a range) */
    reset(0); d.header_type = 0;
    def_bar(0, 0xCu, 1ull << 30, 1);
    CHECK(ax_pci_probe_bars(&d) == 0 && d.bar[0].type == AX_PCI_BAR_MEM64);
    bar_mask[5] = 0; /* upper dword becomes read-only after probing, so an above-4G base cannot stick */
    struct ax_pci_window w9 = { 0, 0, 0x140000000ull, 0x200000000ull, 0, 0 };
    CHECK(ax_pci_assign_bars(&d, &w9) == -1);
    CHECK(d.bar[0].base == 0 && w9.mem_base == 0x140000000ull);
    CHECK(cfg[4] == 0xC && cfg[5] == 0 && (u16)cfg[1] == 3);

    /* restore write itself reads back wrong: must be logged (one printk line), window still unchanged */
    reset(0); d.header_type = 0;
    def_bar(0, 0x0u, 4096, 0);
    CHECK(ax_pci_probe_bars(&d) == 0);
    struct ax_pci_window w10 = { 0, 0, 0x90000000u, 0x91000000u, 0, 0 };
    mock_printk_lines = 0; corrupt_arm = 1;
    CHECK(ax_pci_assign_bars(&d, &w10) == -1);
    corrupt_arm = 0;
    CHECK(d.bar[0].base == 0 && w10.mem_base == 0x90000000u);
    CHECK(mock_printk_lines == 1 && strstr(mock_printk_last, "stuck") != NULL);
    mock_printk_lines = 0;

    /* ...and a clean failed assign (restore sticks) logs nothing */
    reset(0); d.header_type = 0;
    def_bar(0, 0x0u, 0x100000, 0);
    CHECK(ax_pci_probe_bars(&d) == 0);
    struct ax_pci_window w11 = { 0, 0, 0x90000000u, 0x90010000u, 0, 0 };
    CHECK(ax_pci_assign_bars(&d, &w11) == -1 && mock_printk_lines == 0);

    /* map */
    reset(0); d.header_type = 0;
    def_bar(0, 0x0u, 4096, 0); def_bar(1, 0x1u, 16, 0); cfg[5] = 0xC000 | 1;
    CHECK(ax_pci_probe_bars(&d) == 0);
    CHECK(ax_pci_map_bar(&d, 0) == NULL && map_calls == 0); /* unassigned */
    d.bar[0].base = 0xFEB00000u;
    CHECK(ax_pci_map_bar(&d, 0) == (void *)0x1000 && map_phys == 0xFEB00000u && map_len == 4096);
    CHECK(ax_pci_map_bar(&d, 1) == NULL);  /* IO */
    CHECK(ax_pci_map_bar(&d, 6) == NULL && ax_pci_map_bar(&d, -1) == NULL && ax_pci_map_bar(NULL, 0) == NULL);

    printf("test_bar: %d checks, %d failures (MOCK)\n", checks, fails);
    return fails ? 1 : 0;
}
