/* SPDX-License-Identifier: MIT */
/* AXFLAGS: -Ikernel/drivers/usb -DW13_STRONG_RINGS */
/* AXSRC: kernel/drivers/usb/xhci_core.c */
/* Authored by L01-W13 (review of xhci_core b886182e), adopted by W05 with two expectation changes marked
 * ADOPTED: F1 accepts either safe outcome, F2 expects the new loud failure. MOCK review tests for xhci_core.c (L01-W13). Software models only, not hardware. Exit code 0 = all pass,
 * 1 = some check failed. Uses W08's fakexhci. Each test group names the finding / mutant it targets (Fn / Kn). */
#include "fakexhci.h"
#include "fbtest.h"
#include "nodump.h"
#include <ax/xhci.h>
#include <ax/dma.h>
#include "xhci_core.h"
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

static int log_lines; static char log_last[256];
void printk(const char *f, ...) { va_list ap; va_start(ap, f); vsnprintf(log_last, sizeof log_last, f, ap); va_end(ap); log_lines++; }
static struct fakexhci *FX_CUR;
void ax_udelay(uint32_t us) { if (FX_CUR) fx_advance(FX_CUR, us); }

/* --- PCI / mmio stubs with counters --- */
static struct ax_pci_dev PDEV; static int have_dev, unmap_calls, enable_calls, last_enable_bits, map_calls, bad_enable;
static void *mapbuf; static size_t unmap_len;
void ax_mmio_unmap(void *v, size_t l) { (void)v; unmap_len = l; unmap_calls++; }
const struct ax_pci_dev *ax_pci_find_class(u32 c, u32 m, int n) { (void)c; (void)m; (void)n; return have_dev ? &PDEV : NULL; }
int ax_pci_enable(const struct ax_pci_dev *d, u16 b) { (void)d; enable_calls++; last_enable_bits = b; return bad_enable ? -1 : 0; }
void *ax_pci_map_bar(const struct ax_pci_dev *d, int b) { (void)d; (void)b; map_calls++; return mapbuf; }
static uint64_t bus_add;
uint64_t ax_phys_to_bus(uint64_t p) { return p + bus_add; }

/* --- DMA mock records alignment and flags --- */
#define ARENA (4u << 20)
static uint8_t *arena; static size_t used; static int live, nblk, nalloc, mis_first; static size_t al_arg[8], sz_arg[8]; static uint32_t fl_arg[8];
struct blk { void *v; size_t sz; int live; } blks[32];
void *ax_dma_alloc_flags(size_t size, size_t align, uint32_t flags, uint64_t *phys)
{
    size_t off = (used + 4095) & ~(size_t)4095, rounded = (size + 4095) & ~(size_t)4095;
    if (off + rounded > ARENA || nblk >= 32) return NULL;
    if (nalloc < 8) { al_arg[nalloc] = align; fl_arg[nalloc] = flags; sz_arg[nalloc] = size; }
    nalloc++;
    used = off + rounded; memset(arena + off, 0, size);
    blks[nblk++] = (struct blk){ arena + off, size, 1 }; live++;
    if (mis_first && nalloc == 1) { mis_first = 0; blks[nblk-1].v = arena + off + 4032; *phys = (uint64_t)(uintptr_t)(arena + off + 4032); return arena + off + 4032; }
    *phys = (uint64_t)(uintptr_t)(arena + off);
    return arena + off;
}
void *ax_dma_alloc(size_t s, size_t a, uint64_t *p) { return ax_dma_alloc_flags(s, a, 0, p); }
void ax_dma_free(void *v, size_t size)
{
    int i;
    for (i = 0; i < nblk; i++) if (blks[i].v == v && blks[i].live) { (void)size; blks[i].live = 0; live--; return; }
}

/* --- hook stubs (strong, counted) for the bringup tests --- */
static int rings_init_calls, rings_free_calls, enum_calls, rings_init_rc;
#ifdef W13_STRONG_RINGS
int xhci_rings_init(struct ax_xhci *x, u32 c, u32 e) { (void)x; (void)c; (void)e; rings_init_calls++; return rings_init_rc; }
void xhci_rings_free(struct ax_xhci *x) { (void)x; rings_free_calls++; }
#endif

/* --- hw wrapper: offset remap + injected values --- */
static struct ax_xhci_hw INNER, WRAP; static struct ax_xhci X;
static int force_hch, protocol_first, caplist_mode, force_sts, clamp_cfg, smi_probe; static uint32_t smi_wr; static int dcb_seq; static int dcb_lo_at, dcb_hi_at; static uint32_t allones_off = 0xFFFFFFFFu;
static uint64_t w_read(void *c, uint32_t off, uint8_t w)
{
    uint64_t v;
    (void)c;
    if (off == allones_off) return 0xFFFFFFFFu;
    if (smi_probe && off == 0x3004) return 0xFFFFFFFFu;
    if (protocol_first) {                       /* extended caps at 0x3000: Supported Protocol first, Legacy at 0x3010 */
        if (off == 0x3000) return caplist_mode == 1 ? 0xFFFFFFFFu : (0x02u | ((caplist_mode == 2 ? 0u : 4u) << 8));
        if (off >= 0x3004 && off < 0x3010) return 0;
        if (off >= 0x3010 && off < 0x3018) off -= 0x10;
    }
    v = INNER.read(INNER.ctx, off, w);
    if (force_hch && off == X.op_off + XHCI_OP_USBSTS) v |= XHCI_STS_HCH;
    if (force_sts && off == X.op_off + XHCI_OP_USBSTS && !(v & XHCI_STS_HCH)) v |= (uint32_t)force_sts;
    return v;
}
static void w_write(void *c, uint32_t off, uint8_t w, uint64_t v)
{
    (void)c;
    if (protocol_first) { if (off >= 0x3000 && off < 0x3010) return; if (off >= 0x3010 && off < 0x3018) off -= 0x10; }
    if (off == 0x3004) smi_wr = (uint32_t)v;
    if (off == X.op_off + XHCI_OP_DCBAAP) dcb_lo_at = ++dcb_seq;
    if (off == X.op_off + XHCI_OP_DCBAAP + 4) dcb_hi_at = ++dcb_seq;
    if (clamp_cfg && off == X.op_off + XHCI_OP_CONFIG) v = (v & ~0xFFull) | ((v & 0xFF) - 1);
    INNER.write(INNER.ctx, off, w, v);
}
static void w_delay(void *c, uint32_t us) { (void)c; INNER.delay_us(INNER.ctx, us); }

static int setup(const struct fx_cfg *cfg, uint32_t mmio_len)
{
    FX_CUR = NULL; log_lines = 0; used = 0; live = 0; nblk = 0; nalloc = 0; memset(blks, 0, sizeof blks);
    unmap_calls = 0; force_hch = 0; force_sts = 0; clamp_cfg = 0; smi_probe = 0; smi_wr = 0; dcb_seq = 0; dcb_lo_at = dcb_hi_at = 0; protocol_first = 0; caplist_mode = 0; allones_off = 0xFFFFFFFFu;
    rings_init_calls = rings_free_calls = enum_calls = rings_init_rc = 0;
    FX_CUR = fx_new(cfg); fx_set_phys_map(FX_CUR, fx_phys_identity, NULL);
    INNER = fx_hw(FX_CUR); WRAP = INNER; WRAP.read = w_read; WRAP.write = w_write; WRAP.delay_us = w_delay;
    memset(&X, 0, sizeof X); X.hw = &WRAP; X.mmio_len = mmio_len;
    return 0;
}
static void done(void) { xhci_core_teardown(&X); fx_free(FX_CUR); FX_CUR = NULL; }

/* scripted hw for PORTSC tests: read returns rdv, write records */
static uint32_t s_rd, s_wr; static int s_nwr;
static uint64_t s_read(void *c, uint32_t off, uint8_t w) { (void)c; (void)off; (void)w; return s_rd; }
static void s_write(void *c, uint32_t off, uint8_t w, uint64_t v) { (void)c; (void)off; (void)w; s_wr = (uint32_t)v; s_nwr++; }
static void s_delay(void *c, uint32_t us) { (void)c; (void)us; }

static void fill_find_dev(uint64_t size, uint8_t type)
{
    memset(&PDEV, 0, sizeof PDEV);
    PDEV.class_code = 0x0c0330u; PDEV.bar[0].type = type; PDEV.bar[0].base = 0xFEBF0000ull; PDEV.bar[0].size = size;
    have_dev = 1; bad_enable = 0; map_calls = 0; enable_calls = 0; last_enable_bits = 0; unmap_calls = 0;
}

int main(void)
{
    struct fx_cfg c; int r, i;
    FBT_BEGIN("xhci_core review (W13)");
    arena = mmap(NULL, ARENA, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    CHECK(arena != MAP_FAILED);

    /* K1 PORTSC read-modify-write: expectation written from the xHCI PORTSC bit table, not from the driver. */
    { static const struct { uint32_t rd, set, ack, want; } t[] = {
        { 0x0E00C3E0u, 0, 0, 0x0E00C3E0u },                 /* PLS, PP, PIC, WCE, WDE, WOE are RW: kept */
        { 1u << 14, 0, 0, 1u << 14 }, { 1u << 15, 0, 0, 1u << 15 }, { 1u << 25, 0, 0, 1u << 25 },
        { 1u << 26, 0, 0, 1u << 26 }, { 1u << 27, 0, 0, 1u << 27 }, { 1u << 9, 0, 0, 1u << 9 },
        { 1u << 4, 0, 0, 0 }, { 1u << 31, 0, 0, 0 },       /* PR, WPR are RW1S: echoing re-triggers a reset */
        { 1u << 1, 0, 0, 0 },                               /* PED RW1CS: echoing disables the port */
        { 1u << 16, 0, 0, 0 },                              /* LWS strobe */
        { 0x01FC0000u, 0, 0, 0 },                           /* change bits read as 1 are not acked implicitly */
        { 0, 0, 1u << 1, 0 }, { 0, 0, (1u << 4) | (1u << 31), 0 },   /* ack can only name change bits */
        { 0, 0, 1u << 17, 1u << 17 }, { 0, 1u << 4, 0, 1u << 4 } };
      struct ax_xhci_hw h = { s_read, s_write, s_delay, NULL, NULL };
      for (i = 0; i < (int)(sizeof t / sizeof t[0]); i++) {
        memset(&X, 0, sizeof X); X.hw = &h; X.op_off = 0x20; s_rd = t[i].rd; s_nwr = 0; s_wr = 0xDEAD;
        xhci_portsc_update(&X, 0, t[i].set, t[i].ack);
        if (s_nwr != 1 || s_wr != t[i].want) { printf("  K1 case %d: rd=%08x set=%08x ack=%08x wrote %08x want %08x\n", i, t[i].rd, t[i].set, t[i].ack, s_wr, t[i].want); fbt_fail++; } else fbt_pass++;
      } }

    /* K2 DBOFF / RTSOFF reserved low bits must be masked (DBOFF 1:0, RTSOFF 4:0) */
    fx_cfg_default(&c); c.db_off = 0x1003; c.rts_off = 0x201F; setup(&c, 0x10000); r = xhci_core_setup(&X);
    CHECK_EQ(r, 0); CHECK_EQ(X.db_off, 0x1000); CHECK_EQ(X.rt_off, 0x2000); done();

    /* K3 MaxIntrs is 11 bits (HCSPARAMS1 18:8) */
    fx_cfg_default(&c); c.max_intrs = 1024; setup(&c, 0x10000); r = xhci_core_setup(&X);
    CHECK_EQ(r, 0); CHECK_EQ(X.max_intrs, 1024); done();

    /* K4 extended capability walk: a non-legacy capability first (QEMU's xHCI has only Supported Protocol caps,
     * real ones put them after Legacy). Next pointer is in DWORDS. Legacy must still be found and taken over. */
    fx_cfg_default(&c); c.legacy_handoff = 1; c.bios_release_us = 2000; setup(&c, 0x10000); protocol_first = 1;
    r = xhci_core_setup(&X); CHECK_EQ(r, 0);
    { uint32_t v = (uint32_t)INNER.read(INNER.ctx, 0x3000, 4); CHECK_EQ(v & (1u << 24), 1u << 24); CHECK_EQ(v & (1u << 16), 0); }
    CHECK_EQ(log_lines, 1); done();
    /* the list ends at a capability with next = 0 and no legacy cap: one info line, no loop warning */
    fx_cfg_default(&c); c.legacy_handoff = 1; setup(&c, 0x10000); protocol_first = 1; caplist_mode = 2; r = xhci_core_setup(&X);
    CHECK_EQ(r, 0); CHECK_EQ(log_lines, 1); done();
    /* header reads all ones: say so and carry on */
    fx_cfg_default(&c); c.legacy_handoff = 1; setup(&c, 0x10000); protocol_first = 1; caplist_mode = 1; r = xhci_core_setup(&X);
    CHECK_EQ(r, 0); CHECK_EQ(log_lines, 2); done();

    /* K5 forced takeover keeps the OS-owned bit */
    fx_cfg_default(&c); c.legacy_handoff = 1; c.bios_release_us = 0xFFFFFFFFu; setup(&c, 0x10000);
    r = xhci_core_setup(&X); CHECK_EQ(r, 0);
    CHECK_EQ((uint32_t)INNER.read(INNER.ctx, 0x3000, 4) & (1u << 24), 1u << 24); done();

    /* K6 bus addresses: DCBAAP, DCBAA[0] and the scratchpad array hold BUS addresses, and with AC64=0 a bus
     * address above 4 GiB is refused. */
    fx_cfg_default(&c); c.ac64 = 1; c.scratchpads = 35; setup(&c, 0x10000); bus_add = 1ull << 32;
    r = xhci_core_setup(&X); CHECK_EQ(r, 0);
    CHECK_EQ(X.dcbaa[0], X.scratch_arr_phys + bus_add);
    { int ok = 1; for (i = 0; i < 35; i++) if (X.scratch_arr[i] != X.scratch_bufs_phys + (uint64_t)i * 4096 + bus_add) ok = 0; CHECK(ok); }
    CHECK_EQ((uint32_t)INNER.read(INNER.ctx, X.op_off + XHCI_OP_DCBAAP + 4, 4), 1u + (uint32_t)(X.dcbaa_phys >> 32));
    done();
    fx_cfg_default(&c); c.ac64 = 0; setup(&c, 0x10000); bus_add = 1ull << 32; r = xhci_core_setup(&X);
    CHECK(r < 0); CHECK_EQ(live, 0); done(); bus_add = 0;

    /* K7 alignment requested from the allocator: DCBAA and scratch array 64, scratch pages = PAGESIZE (4096) */
    fx_cfg_default(&c); c.scratchpads = 4; setup(&c, 0x10000); r = xhci_core_setup(&X); CHECK_EQ(r, 0);
    CHECK_EQ(nalloc, 3); CHECK(al_arg[0] >= 64); CHECK(al_arg[1] >= 64); CHECK(al_arg[2] >= 4096);
    CHECK_EQ(al_arg[2] & 4095, 0); done();

    /* K8 validation boundaries */
    fx_cfg_default(&c); c.cap_len = 0x14; setup(&c, 0x10000); r = xhci_core_setup(&X); CHECK(r < 0); CHECK_EQ(log_lines, 1); done();
    fx_cfg_default(&c); c.db_off = 0x600; c.rts_off = 0x800; setup(&c, 0x1020); r = xhci_core_setup(&X); /* doorbell 9 dwords need 0x24 */
    CHECK(r == 0); done();   /* 0x600+0x24 fits: control */
    fx_cfg_default(&c); c.db_off = 0x1000; c.rts_off = 0x800; setup(&c, 0x1020); r = xhci_core_setup(&X); CHECK(r < 0); done();
    fx_cfg_default(&c); c.db_off = 0x600; c.rts_off = 0x800; setup(&c, 0x830); r = xhci_core_setup(&X); CHECK(r < 0); done();

    /* K9 xhci_wait32: a register that reads all ones is "device gone", even for mask 0 */
    fx_cfg_default(&c); setup(&c, 0x10000); allones_off = 0x20; CHECK(!xhci_wait32(&X, 0x20, 0, 0, 1000)); done();

    /* K10 BAR handling in xhci_find / ax_xhci_init: enable MEM+MASTER, map once, unmap on failure paths */
    mapbuf = calloc(1, 0x4000);
    fill_find_dev(0x4000, AX_PCI_BAR_MEM64); memset(&X, 0, sizeof X); r = xhci_find(&X);
    CHECK_EQ(r, 0); CHECK_EQ(enable_calls, 1); CHECK_EQ(last_enable_bits, AX_PCI_CMD_MEM | AX_PCI_CMD_MASTER);
    CHECK_EQ(X.mmio_len, 0x4000); CHECK(X.mapped); xhci_core_teardown(&X); CHECK_EQ(unmap_calls, 1); CHECK_EQ(unmap_len, 0x4000);
    fill_find_dev(2u << 20, AX_PCI_BAR_MEM32); memset(&X, 0, sizeof X); r = xhci_find(&X);
    CHECK(r < 0); CHECK_EQ(map_calls, 0); CHECK_EQ(enable_calls, 0);     /* oversize BAR: refuse before enabling or mapping */
    fill_find_dev(0x4000, AX_PCI_BAR_IO); memset(&X, 0, sizeof X); r = xhci_find(&X); CHECK(r < 0); CHECK_EQ(map_calls, 0);
    have_dev = 0; memset(&X, 0, sizeof X); r = xhci_find(&X); CHECK_EQ(r, AX_XHCI_NONE);
    /* ax_xhci_init on a BAR that reads zero: setup fails, init must unmap (real readl on the host buffer) */
    fill_find_dev(0x4000, AX_PCI_BAR_MEM64); log_lines = 0;
    r = ax_xhci_init(); CHECK(r < 0); CHECK_EQ(unmap_calls, 1); CHECK_EQ(map_calls, 1);
    r = ax_xhci_init(); CHECK(r < 0); CHECK_EQ(map_calls, 1);            /* no retry after failure */
    free(mapbuf);


    /* K12 USBLEGCTLSTS: SMI enables (bits 0,4,13,14,15) cleared, RW1C status bits 29..31 acknowledged */
    fx_cfg_default(&c); c.legacy_handoff = 1; c.bios_release_us = 1000; setup(&c, 0x10000); smi_probe = 1;
    r = xhci_core_setup(&X); CHECK_EQ(r, 0);
    CHECK_EQ(smi_wr & ((1u << 0) | (1u << 4) | (1u << 13) | (1u << 14) | (1u << 15)), 0);
    CHECK_EQ(smi_wr & 0xE0000000u, 0xE0000000u); done();

    /* K13 xhci_start must fail on HSE (bit 2) and on HCE (bit 12) even when HCH cleared */
    fx_cfg_default(&c); setup(&c, 0x10000); r = xhci_core_setup(&X); CHECK_EQ(r, 0); force_sts = XHCI_STS_HSE;
    CHECK(xhci_start(&X) < 0); CHECK(X.state != XHCI_ST_RUNNING); done();
    fx_cfg_default(&c); setup(&c, 0x10000); r = xhci_core_setup(&X); CHECK_EQ(r, 0); force_sts = XHCI_STS_HCE;
    CHECK(xhci_start(&X) < 0); CHECK(X.state != XHCI_ST_RUNNING); done();

    /* K14 CONFIG read-back: a controller that keeps a smaller MaxSlotsEn must fail setup and free everything */
    fx_cfg_default(&c); setup(&c, 0x10000); clamp_cfg = 1; r = xhci_core_setup(&X); CHECK(r < 0); CHECK_EQ(live, 0); done();

    /* K15 DCBAA must not cross a 4 KiB boundary (spec Table 6-1, boundary = page): a misplaced block is refused */
    fx_cfg_default(&c); setup(&c, 0x10000); mis_first = 1; r = xhci_core_setup(&X); CHECK(r < 0); CHECK_EQ(live, 0); done(); mis_first = 0;

    /* K16 scratchpad pages are scratch_count * 4096 bytes */
    fx_cfg_default(&c); c.scratchpads = 4; setup(&c, 0x10000); r = xhci_core_setup(&X); CHECK_EQ(r, 0);
    CHECK_EQ(sz_arg[1], 4 * 8); CHECK_EQ(sz_arg[2], 4 * 4096); done();

    /* K17 port register window checked on its own */
    fx_cfg_default(&c); c.max_ports = 255; c.db_off = 0x300; c.rts_off = 0x380; setup(&c, 0x500); r = xhci_core_setup(&X); CHECK(r < 0); CHECK_EQ(log_lines, 1);
    CHECK(strstr(log_last, "port") != NULL); done();

    /* K18 64-bit registers written as two dwords: low first (xHCI 5.1) */
    fx_cfg_default(&c); setup(&c, 0x10000); r = xhci_core_setup(&X); CHECK_EQ(r, 0); CHECK(dcb_lo_at && dcb_hi_at && dcb_lo_at < dcb_hi_at); done();

    /* F1 (finding): teardown must never free the DCBAA while a controller that did not halt may still use it.
     * ADOPTED: two safe outcomes are accepted: (a) HCRST stopped it, DCBAAP cleared, memory freed; (b) it could not
     * be stopped, DCBAAP untouched and the memory leaked. Forbidden: freed memory with DCBAAP still set. */
    fx_cfg_default(&c); c.hch_stuck = 1; setup(&c, 0x10000);
    r = xhci_core_setup(&X); CHECK_EQ(r, 0); r = xhci_start(&X); CHECK_EQ(r, 0);
    xhci_core_teardown(&X);
    { uint32_t sts = (uint32_t)INNER.read(INNER.ctx, 0x20 + XHCI_OP_USBSTS, 4);
      uint32_t dcb = (uint32_t)INNER.read(INNER.ctx, 0x20 + XHCI_OP_DCBAAP, 4);
      if (live == 0) CHECK((sts & XHCI_STS_HCH) && dcb == 0);   /* freed: must be stopped and detached */
      else CHECK(dcb != 0); }                                    /* leaked: nothing else was touched */
    fx_free(FX_CUR); FX_CUR = NULL;

    /* F2 (finding): with no ring/port slice linked, bringup must not report a running controller silently.
     * Built with -DW13_STRONG_RINGS the ring hooks are strong, the port hook stays the weak no-op. */
    #ifdef W13_STRONG_RINGS
    fx_cfg_default(&c); setup(&c, 0x10000); r = xhci_bringup(&X);
    CHECK(r < 0); CHECK_EQ(rings_init_calls, 1);     /* ADOPTED: a missing port slice now fails loudly */
    CHECK(strstr(log_last, "port layer") != NULL); CHECK_EQ(rings_free_calls, 1); CHECK_EQ(live, 0);
    done();
    /* K11 start failure after rings_init: rings_free must run */
    fx_cfg_default(&c); setup(&c, 0x10000); force_hch = 1; r = xhci_bringup(&X); CHECK(r < 0); CHECK_EQ(rings_free_calls, 1);
    CHECK_EQ(live, 0); fx_free(FX_CUR); FX_CUR = NULL;
    #endif
    return FBT_END();
}
