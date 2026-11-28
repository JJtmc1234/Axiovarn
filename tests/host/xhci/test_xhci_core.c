/* SPDX-License-Identifier: MIT */
/* MOCK test of kernel/drivers/usb/xhci_core.c (T031 slice B, W05). Everything here is a software model:
 * an in-file xHCI register model (written from the spec tables, with HCRST/CNR/HCH/legacy-handoff behaviour and
 * fault knobs) behind the ax_xhci_hw hooks, and a mock DMA allocator with size tracking and a fail-Nth injector.
 * It is not hardware and says so in its output. W08's fake xHCI model replaces the register model later. */
/* AXSRC: kernel/drivers/usb/xhci_core.c */
/* AXFLAGS: -Ikernel/drivers/usb */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>
#include <sys/prctl.h>
#include <ax/xhci.h>
#include <ax/dma.h>
#include "xhci_core.h"

/* Core-dump lesson (Archie): execve resets dumpable, so the binary itself must clear it before main. */
__attribute__((constructor)) static void no_core(void) { prctl(PR_SET_DUMPABLE, 0, 0, 0, 0); }

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

/* ---------------- mock printk: count and keep the last line ---------------- */
static int log_lines; static char log_last[256];
void printk(const char *f, ...)
{
    va_list ap; va_start(ap, f); vsnprintf(log_last, sizeof log_last, f, ap); va_end(ap); log_lines++;
}
void ax_udelay(uint32_t us) { (void)us; }

/* ---------------- mock DMA: arena, size tracking, fail-Nth ---------------- */
#define ARENA (8u << 20)
static uint8_t *arena; static size_t arena_used;
struct blk { void *v; size_t size; uint64_t phys; int live; };
static struct blk blks[64]; static int nblk, alloc_calls, fail_at, last_flags, any_non32;
static uint64_t phys_base_hi; static int misalign_at; static uint64_t misalign_by;   /* 0: below 4 GiB, else above */
void *ax_dma_alloc_flags(size_t size, size_t align, uint32_t flags, uint64_t *phys)
{
    size_t a = align ? align : 1, off;
    alloc_calls++; last_flags = (int)flags;
    if (fail_at && alloc_calls == fail_at) return NULL;
    off = (arena_used + 4095) & ~(size_t)4095;      /* block aligned to a page, like the real allocator */
    if (off + ((size + 4095) & ~(size_t)4095) > ARENA) return NULL;
    (void)a;
    arena_used = off + ((size + 4095) & ~(size_t)4095);
    memset(arena + off, 0, size);
    blks[nblk++] = (struct blk){ arena + off, size, (phys_base_hi ? phys_base_hi : 0x10000000ull) + off, 1 };
    if (!(flags & AX_DMA_32BIT) && !phys_base_hi) { /* a 64-bit-capable allocation may land above 4 GiB */ }
    if (misalign_at && alloc_calls == misalign_at) blks[nblk - 1].phys += misalign_by;
    *phys = blks[nblk - 1].phys;
    if (flags & AX_DMA_32BIT) { if (*phys + size > (1ull << 32)) any_non32++; }
    return arena + off;
}
void *ax_dma_alloc(size_t s, size_t a, uint64_t *p) { return ax_dma_alloc_flags(s, a, 0, p); }
static int bad_free;
void ax_dma_free(void *v, size_t size)
{
    int i;
    if (!v) return;
    for (i = 0; i < nblk; i++) if (blks[i].v == v && blks[i].live) { if (blks[i].size != size) bad_free++; blks[i].live = 0; return; }
    bad_free++;
}
uint64_t ax_phys_to_bus(uint64_t p) { return p; }
static int live_blocks(void) { int i, n = 0; for (i = 0; i < nblk; i++) n += blks[i].live; return n; }

/* mmio mocks, only referenced by xhci_find/teardown */
void ax_mmio_unmap(void *v, size_t l) { (void)v; (void)l; }
const struct ax_pci_dev *ax_pci_find_class(u32 c, u32 m, int n) { (void)c; (void)m; (void)n; return NULL; }
int ax_pci_enable(const struct ax_pci_dev *d, u16 b) { (void)d; (void)b; return 0; }
void *ax_pci_map_bar(const struct ax_pci_dev *d, int b) { (void)d; (void)b; return NULL; }
void *memset(void *, int, size_t);

/* ---------------- register model ---------------- */
struct model {
    uint32_t reg[0x4000];                 /* 64 KiB BAR as dwords */
    uint32_t len;                         /* BAR size reported to the core */
    uint32_t cap_len, op, rt, db;         /* layout */
    uint32_t cmd, hch, cnr;               /* live state */
    int hcrst_left, cnr_left, halt_left, run_left, bios_left;
    /* knobs: steps (delay calls) until the event; -1 means never */
    int hcrst_steps, cnr_steps, halt_steps, run_steps, bios_steps;
    uint32_t xecp_dw;                     /* first extended capability, in dwords from BAR base */
    int ticks;
    uint32_t last_dcbaap_lo, last_dcbaap_hi; int dcbaap_hi_after_lo;
    int bad_width, hch_stuck, cnr_at_hcrst, zero_delays;
};
static uint32_t pre_config;   /* initial CONFIG register value (reserved/RW bits the driver must keep) */
static struct model M;
#define OPR(r) (M.op + (r))

static uint64_t m_read(void *c, uint32_t off, uint8_t w)
{
    (void)c;
    if (w != 4 || (off & 3) || off >= M.len) { M.bad_width++; return 0xFFFFFFFFu; }
    if (off == OPR(XHCI_OP_USBCMD)) return M.cmd;
    if (off == OPR(XHCI_OP_USBSTS)) return (M.hch ? XHCI_STS_HCH : 0) | (M.cnr ? XHCI_STS_CNR : 0);
    return M.reg[off / 4];
}
static void m_write(void *c, uint32_t off, uint8_t w, uint64_t v)
{
    (void)c;
    if (w != 4 || (off & 3) || off >= M.len) { M.bad_width++; return; }
    if (off == OPR(XHCI_OP_USBCMD)) {
        uint32_t nv = (uint32_t)v;
        if (nv & XHCI_CMD_HCRST) { M.cnr_at_hcrst = (int)M.cnr; if (M.hcrst_steps >= 0) M.hcrst_left = M.hcrst_steps + 1; M.cmd = nv; return; }
        if ((nv & XHCI_CMD_RS) && !(M.cmd & XHCI_CMD_RS)) { if (M.run_steps >= 0) M.run_left = M.run_steps + 1; if (M.run_steps == 0) M.hch = 0; }
        if (!(nv & XHCI_CMD_RS) && (M.cmd & XHCI_CMD_RS)) { if (M.halt_steps >= 0) M.halt_left = M.halt_steps + 1; if (M.halt_steps == 0) M.hch = 1; }
        M.cmd = nv; return;
    }
    if (off == OPR(XHCI_OP_USBSTS)) return;
    if (off == OPR(XHCI_OP_DCBAAP) + 4) M.dcbaap_hi_after_lo = (M.last_dcbaap_lo != 0xDEADu);
    if (off == M.xecp_dw * 4 && M.xecp_dw) {       /* USBLEGSUP: OS-owned write starts the BIOS release */
        uint32_t old = M.reg[off / 4];
        M.reg[off / 4] = (uint32_t)v;
        if (((uint32_t)v & XHCI_LEGSUP_OS) && !(old & XHCI_LEGSUP_OS) && M.bios_steps >= 0) M.bios_left = M.bios_steps + 1;
        return;
    }
    if (M.xecp_dw && off == M.xecp_dw * 4 + 4) {   /* USBLEGCTLSTS: bits 31:29 are RW1C */
        uint32_t cur = M.reg[off / 4], nv = (uint32_t)v;
        M.reg[off / 4] = (nv & ~(0x7u << 29)) | (cur & ~nv & (0x7u << 29));
        return;
    }
    M.reg[off / 4] = (uint32_t)v;
}
static void m_delay(void *c, uint32_t us)
{
    (void)c; M.ticks++; if (us == 0) M.zero_delays++;
    if (M.hcrst_left > 0 && --M.hcrst_left == 0) { M.cmd = 0; M.hch = M.hch_stuck ? 0 : 1; M.cnr = 1; M.cnr_left = M.cnr_steps >= 0 ? M.cnr_steps + 1 : 0; }
    if (M.cnr && M.cnr_left > 0 && --M.cnr_left == 0) M.cnr = 0;
    if (M.halt_left > 0 && --M.halt_left == 0) M.hch = 1;
    if (M.run_left > 0 && --M.run_left == 0) M.hch = 0;
    if (M.bios_left > 0 && --M.bios_left == 0) M.reg[M.xecp_dw] &= ~XHCI_LEGSUP_BIOS;
}
static const struct ax_xhci_hw HW = { m_read, m_write, m_delay, NULL, NULL };

struct cfg { int slots, ports, intrs, scratch_hi, scratch_lo, ac64, csz, bios_owned, legacy, pagesize_4k, cap_len, running;
             int len, hcrst, cnr, halt, run, bios, xecp_loop, xecp_wild;
             int cnr0, hch_stuck; };   /* cnr0: CNR set at start for N steps (-1 never clears); hch_stuck: HCH never set after reset */
static struct cfg C(void)
{
    struct cfg c = { 8, 4, 2, 0, 0, 1, 0, 0, 0, 1, 0x20, 0, 0x10000, 2, 3, 2, 2, 3, 0, 0, 0, 0 };
    return c;
}
static void model_init(const struct cfg *c)
{
    memset(&M, 0, sizeof M);
    M.len = (uint32_t)c->len; M.cap_len = (uint32_t)c->cap_len; M.op = M.cap_len;
    M.db = 0x2000; M.rt = 0x3000;
    M.reg[0] = M.cap_len | (0x0100u << 16);
    M.reg[1] = (uint32_t)c->slots | ((uint32_t)c->intrs << 8) | ((uint32_t)c->ports << 24);
    M.reg[2] = ((uint32_t)c->scratch_hi << 21) | ((uint32_t)c->scratch_lo << 27);
    M.xecp_dw = c->legacy ? 0x1000 / 4 : 0;
    M.reg[4] = (uint32_t)c->ac64 | ((uint32_t)c->csz << 2) | (M.xecp_dw << 16);
    M.reg[5] = M.db; M.reg[6] = M.rt;
    M.reg[M.op / 4 + 2] = c->pagesize_4k ? 1u : 2u;
    M.reg[M.op / 4 + XHCI_OP_CONFIG / 4] = pre_config;
    M.hcrst_steps = c->hcrst; M.cnr_steps = c->cnr; M.halt_steps = c->halt; M.run_steps = c->run; M.bios_steps = c->bios;
    M.hch = c->running ? 0 : 1; M.cmd = c->running ? XHCI_CMD_RS : 0;
    if (c->legacy) {
        M.reg[M.xecp_dw] = XHCI_XCAP_LEGACY | (c->xecp_loop ? 0u : 0u) | (c->bios_owned ? XHCI_LEGSUP_BIOS : 0);
        M.reg[M.xecp_dw + 1] = 0x0000FFFF | 1u;   /* SMI enables on */
        if (c->xecp_loop) M.reg[M.xecp_dw] = 5u | (0u << 8);
    }
    if (c->xecp_loop) {           /* 100 entries of next=1: longer than the walker's step cap, all inside the BAR */
        uint32_t k;
        M.xecp_dw = 0x1000 / 4; M.reg[4] = (M.reg[4] & 0xFFFF) | (M.xecp_dw << 16);
        for (k = 0; k < 100; k++) M.reg[M.xecp_dw + k] = 5u | (1u << 8);
    }
    if (c->xecp_wild) { M.reg[4] = (M.reg[4] & 0xFFFF) | (0xFFF0u << 16); }
    M.hch_stuck = c->hch_stuck;
    M.cnr = c->cnr0 != 0; M.cnr_left = c->cnr0 > 0 ? c->cnr0 : 0;
}
static void arena_reset(void)
{
    memset(blks, 0, sizeof blks); nblk = alloc_calls = fail_at = bad_free = any_non32 = misalign_at = 0; arena_used = 0; phys_base_hi = 0;
}

/* strong stand-ins for the W06/W07 hooks: record call order and the RS state at call time */
static char order[32]; static int rings_fail;
static void rec(char c) { size_t n = strlen(order); if (n < sizeof order - 1) { order[n] = c; order[n + 1] = 0; } }
int xhci_rings_init(struct ax_xhci *x, u32 a, u32 b) { (void)x; (void)a; (void)b; rec((M.cmd & XHCI_CMD_RS) ? '!' : 'I'); return rings_fail ? -1 : 0; }
void xhci_rings_free(struct ax_xhci *x) { (void)x; rec('F'); }
static int enum_rc __attribute__((unused));   /* what the port slice reports: failed-device count, or -1 for a dead controller */
#ifndef XHCI_TEST_NOPORT
int xhci_enumerate_ports(struct ax_xhci *x) { (void)x; rec((M.cmd & XHCI_CMD_RS) ? 'E' : '?'); return enum_rc; }
void xhci_ports_free(struct ax_xhci *x) { (void)x; rec('P'); }
#endif

static struct ax_xhci X;
static int run_setup(const struct cfg *c)
{
    model_init(c); arena_reset(); log_lines = 0; memset(&X, 0, sizeof X);
    X.hw = &HW; X.mmio_len = M.len;
    return xhci_core_setup(&X);
}

int main(void)
{
    struct cfg c;
    int r, i;
    arena = malloc(ARENA);
    puts("test_xhci_core: MOCK (in-file xHCI register model + mock DMA, not hardware)");

    /* 1. happy path, no scratchpads, 32-byte contexts, 64-bit capable */
    c = C(); r = run_setup(&c);
    CHECK(r == 0 && X.state == XHCI_ST_SETUP);
    CHECK(X.max_slots == 8 && X.max_slots_en == 8 && X.max_ports == 4 && X.max_intrs == 2);
    CHECK(X.ctx_size == 32 && !X.ctx64 && X.ac64 && X.page_size == 4096 && X.scratch_count == 0);
    CHECK(X.hci_version == 0x0100 && X.op_off == 0x20 && X.rt_off == 0x3000 && X.db_off == 0x2000);
    CHECK(X.dcbaa && (X.dcbaa_phys & 63) == 0 && X.dcbaa_size == 9 * 8 && X.dcbaa[0] == 0);
    CHECK((M.reg[OPR(XHCI_OP_DCBAAP) / 4] | 0) == (uint32_t)X.dcbaa_phys && M.reg[OPR(XHCI_OP_DCBAAP) / 4 + 1] == (uint32_t)(X.dcbaa_phys >> 32));
    CHECK((M.reg[OPR(XHCI_OP_CONFIG) / 4] & 0xFF) == 8);
    CHECK(M.zero_delays == 0);                                     /* every bounded wait really sleeps */
    xhci_core_teardown(&X);
    pre_config = 0x300u; c = C(); r = run_setup(&c); pre_config = 0;  /* U3E|CIE are kept, only MaxSlotsEn is replaced */
    CHECK(r == 0 && M.reg[OPR(XHCI_OP_CONFIG) / 4] == 0x308u);
    CHECK(M.hch == 1 && !(M.cmd & XHCI_CMD_RS) && M.cnr == 0);     /* left halted for the ring layer */
    CHECK(log_lines == 1 && strstr(log_last, "version") != NULL);  /* one info line, no failure lines */
    CHECK(M.bad_width == 0 && live_blocks() == 1);
    xhci_core_teardown(&X);
    CHECK(live_blocks() == 0 && bad_free == 0 && X.dcbaa == NULL && X.state == XHCI_ST_NONE);
    CHECK(M.reg[OPR(XHCI_OP_CONFIG) / 4] == 0 && M.reg[OPR(XHCI_OP_DCBAAP) / 4] == 0);

    /* 2. scratchpads: Hi and Lo fields both used: 1*32 + 3 = 35 pages */
    c = C(); c.scratch_hi = 1; c.scratch_lo = 3; r = run_setup(&c);
    CHECK(r == 0 && X.scratch_count == 35);
    CHECK(X.scratch_arr && (X.scratch_arr_phys & 63) == 0 && X.scratch_bufs && (X.scratch_bufs_phys & 4095) == 0);
    CHECK(X.dcbaa[0] == X.scratch_arr_phys);
    { int ok = 1; for (i = 0; i < 35; i++) if (X.scratch_arr[i] != X.scratch_bufs_phys + (uint64_t)i * 4096) ok = 0; CHECK(ok); }
    CHECK(live_blocks() == 3);
    xhci_core_teardown(&X);
    CHECK(live_blocks() == 0 && bad_free == 0);
    /* Lo only and Hi only */
    c = C(); c.scratch_lo = 31; r = run_setup(&c); CHECK(r == 0 && X.scratch_count == 31); xhci_core_teardown(&X);
    c = C(); c.scratch_hi = 31; r = run_setup(&c); CHECK(r == 0 && X.scratch_count == 31 * 32); xhci_core_teardown(&X);
    CHECK(live_blocks() == 0 && bad_free == 0);

    /* 3. context size from CSZ */
    c = C(); c.csz = 1; r = run_setup(&c); CHECK(r == 0 && X.ctx64 && X.ctx_size == 64); xhci_core_teardown(&X);

    /* 4. AC64 clear forces the 32-bit DMA flag on every allocation */
    c = C(); c.ac64 = 0; c.scratch_lo = 2; r = run_setup(&c);
    CHECK(r == 0 && !X.ac64 && (last_flags & AX_DMA_32BIT) && any_non32 == 0);
    xhci_core_teardown(&X);
    c = C(); c.ac64 = 1; r = run_setup(&c); CHECK(r == 0 && !(last_flags & AX_DMA_32BIT)); xhci_core_teardown(&X);

    /* 5. reset waits: slow but finishing resets succeed, stuck ones fail with exactly one line and no leak */
    c = C(); c.hcrst = 50; c.cnr = 50; r = run_setup(&c); CHECK(r == 0); xhci_core_teardown(&X);
    c = C(); c.cnr = -1; r = run_setup(&c);                       /* CNR never clears after HCRST */
    CHECK(r < 0 && log_lines == 1 && strstr(log_last, "CNR") && live_blocks() == 0 && X.state == XHCI_ST_FAILED);
    c = C(); c.hcrst = -1; r = run_setup(&c);
    CHECK(r < 0 && log_lines == 1 && strstr(log_last, "HCRST") && live_blocks() == 0);
    c = C(); c.running = 1; c.halt = -1; r = run_setup(&c);       /* running controller that never halts */
    CHECK(r < 0 && log_lines == 1 && strstr(log_last, "halt") && live_blocks() == 0);
    c = C(); c.running = 1; r = run_setup(&c);                    /* running controller is halted first, then reset */
    CHECK(r == 0 && M.hch == 1); xhci_core_teardown(&X);
    CHECK(M.ticks > 0);

    /* 5b. CNR is waited for BEFORE the reset is written, and HCH is waited for after it */
    c = C(); c.cnr0 = 6; r = run_setup(&c); CHECK(r == 0 && M.cnr_at_hcrst == 0); xhci_core_teardown(&X);
    c = C(); c.cnr0 = -1; r = run_setup(&c);
    CHECK(r < 0 && log_lines == 1 && strstr(log_last, "before reset") && live_blocks() == 0 && M.cnr_at_hcrst == 0 && !(M.cmd & XHCI_CMD_HCRST));
    c = C(); c.hch_stuck = 1; r = run_setup(&c);
    CHECK(r < 0 && log_lines == 1 && strstr(log_last, "after reset") && live_blocks() == 0);

    /* 5c. a 64-bit controller gets the full 64-bit DCBAAP (low dword first, then high) */
    c = C(); model_init(&c); arena_reset(); phys_base_hi = 0x100000000ull; log_lines = 0; memset(&X, 0, sizeof X);
    X.hw = &HW; X.mmio_len = M.len; r = xhci_core_setup(&X);
    CHECK(r == 0 && X.dcbaa_phys >> 32 == 1 && M.reg[OPR(XHCI_OP_DCBAAP) / 4 + 1] == 1 && M.reg[OPR(XHCI_OP_DCBAAP) / 4] == (uint32_t)X.dcbaa_phys);
    xhci_core_teardown(&X);

    /* 5d. the core checks the allocator's alignment contract instead of trusting it */
    c = C(); model_init(&c); arena_reset(); misalign_at = 1; misalign_by = 32; log_lines = 0; memset(&X, 0, sizeof X);
    X.hw = &HW; X.mmio_len = M.len; r = xhci_core_setup(&X);
    CHECK(r < 0 && log_lines == 1 && live_blocks() == 0 && bad_free == 0);
    c = C(); c.scratch_lo = 2; model_init(&c); arena_reset(); misalign_at = 3; misalign_by = 64; log_lines = 0; memset(&X, 0, sizeof X);
    X.hw = &HW; X.mmio_len = M.len; r = xhci_core_setup(&X);
    CHECK(r < 0 && log_lines == 1 && live_blocks() == 0 && bad_free == 0);
    c = C(); c.scratch_lo = 2; model_init(&c); arena_reset(); misalign_at = 2; misalign_by = 32; log_lines = 0; memset(&X, 0, sizeof X);
    X.hw = &HW; X.mmio_len = M.len; r = xhci_core_setup(&X);
    CHECK(r < 0 && log_lines == 1 && live_blocks() == 0 && bad_free == 0);

    /* 6. BIOS handoff */
    c = C(); c.legacy = 1; c.bios_owned = 1; c.bios = 5; r = run_setup(&c);
    CHECK(r == 0 && !(M.reg[M.xecp_dw] & XHCI_LEGSUP_BIOS) && (M.reg[M.xecp_dw] & XHCI_LEGSUP_OS));
    CHECK((M.reg[M.xecp_dw + 1] & 1u) == 0 && (M.reg[M.xecp_dw + 1] & XHCI_LEGCTL_KEEP) == (0x0000FFFFu & XHCI_LEGCTL_KEEP));
    /* literal expectation (not via the driver's own mask): SMI enables 0,4,13,14,15 off, other RW bits kept */
    CHECK(M.reg[M.xecp_dw + 1] == 0x1FE6u);
    xhci_core_teardown(&X);
    c = C(); c.legacy = 1; c.bios_owned = 1; c.bios = -1; r = run_setup(&c);   /* BIOS never lets go: take over, one log line */
    CHECK(r == 0 && !(M.reg[M.xecp_dw] & XHCI_LEGSUP_BIOS) && (M.reg[M.xecp_dw] & XHCI_LEGSUP_OS));
    CHECK(log_lines == 2);                                                     /* the takeover line + the info line */
    xhci_core_teardown(&X);
    c = C(); c.legacy = 1; c.bios_owned = 0; r = run_setup(&c);                /* cap present, BIOS not owning */
    CHECK(r == 0 && !(M.reg[M.xecp_dw] & XHCI_LEGSUP_OS)); xhci_core_teardown(&X);

    /* 7. extended capability list problems are bounded and not fatal */
    c = C(); c.xecp_loop = 1; r = run_setup(&c);
    CHECK(r == 0 && log_lines == 2 && strstr(log_last, "version") != NULL); xhci_core_teardown(&X);
    c = C(); c.xecp_wild = 1; r = run_setup(&c);
    CHECK(r == 0 && log_lines == 2); xhci_core_teardown(&X);

    /* 8. PAGESIZE without 4 KiB */
    c = C(); c.pagesize_4k = 0; r = run_setup(&c);
    CHECK(r < 0 && log_lines == 1 && strstr(log_last, "4 KiB") && live_blocks() == 0);

    /* 9. layout beyond the BAR, absent device, zero counts */
    c = C(); c.len = 0x2800; r = run_setup(&c); CHECK(r < 0 && log_lines == 1);           /* runtime regs at 0x3000 past the end */
    c = C(); c.len = 0x1000; r = run_setup(&c); CHECK(r < 0 && log_lines == 1);           /* doorbells at 0x2000 past the end */
    c = C(); c.len = 0x100; r = run_setup(&c); CHECK(r < 0 && log_lines == 1);            /* port regs past the end */
    c = C(); c.cap_len = 0x1000; c.len = 0x1000; r = run_setup(&c); CHECK(r < 0 && log_lines == 1);   /* CAPLENGTH beyond BAR */
    c = C(); c.cap_len = 0x12; r = run_setup(&c); CHECK(r < 0 && log_lines == 1);         /* below minimum */
    c = C(); c.slots = 0; r = run_setup(&c); CHECK(r < 0 && log_lines == 1);
    c = C(); c.ports = 0; r = run_setup(&c); CHECK(r < 0 && log_lines == 1);
    c = C(); model_init(&c); memset(M.reg, 0xFF, sizeof M.reg); arena_reset(); log_lines = 0; memset(&X, 0, sizeof X);
    X.hw = &HW; X.mmio_len = M.len; r = xhci_core_setup(&X);
    CHECK(r < 0 && log_lines == 1 && strstr(log_last, "all ones"));

    /* 10. DMA failure at every allocation point: no leak, right sizes, one log line */
    for (i = 1; i <= 3; i++) {
        c = C(); c.scratch_hi = 0; c.scratch_lo = 4; model_init(&c); arena_reset(); log_lines = 0; memset(&X, 0, sizeof X);
        X.hw = &HW; X.mmio_len = M.len; fail_at = i; r = xhci_core_setup(&X);
        CHECK(r < 0 && log_lines == 1 && live_blocks() == 0 && bad_free == 0);
    }

    /* 11. xhci_wait32 never matches a register that reads all ones, and is bounded */
    c = C(); run_setup(&c); { int t0 = M.ticks; CHECK(!xhci_wait32(&X, OPR(XHCI_OP_USBSTS), XHCI_STS_CNR, XHCI_STS_CNR, XHCI_MS(5))); CHECK(M.ticks - t0 <= 51); }
    xhci_core_teardown(&X);

    /* 12. PORTSC update: preserves RWS bits, never writes PED/PR/LWS back, acks only requested change bits */
    c = C(); run_setup(&c);
    M.reg[xhci_portsc_off(&X, 1) / 4] = XHCI_PORTSC_CCS | XHCI_PORTSC_PED | XHCI_PORTSC_PP | (3u << 5) | XHCI_PORTSC_CSC | XHCI_PORTSC_PRC | XHCI_PORTSC_PR | XHCI_PORTSC_LWS;
    xhci_portsc_update(&X, 1, XHCI_PORTSC_PR, XHCI_PORTSC_CSC);
    { uint32_t w = M.reg[xhci_portsc_off(&X, 1) / 4];
      CHECK(w == (XHCI_PORTSC_PP | (3u << 5) | XHCI_PORTSC_PR | XHCI_PORTSC_CSC)); }
    CHECK(xhci_portsc_off(&X, 1) == X.op_off + 0x400 + 0x10);
    xhci_core_teardown(&X);

    /* 13. start / halt and bring-up order with strong stubs for the other slices */
    c = C(); r = run_setup(&c);
    CHECK(r == 0 && xhci_start(&X) == 0 && X.state == XHCI_ST_RUNNING && M.hch == 0);
    CHECK(xhci_halt(&X) == 0 && M.hch == 1); xhci_core_teardown(&X);
    c = C(); c.running = 1; r = run_setup(&c); M.cmd = XHCI_CMD_RS | XHCI_CMD_INTE;   /* halt clears RS only */
    CHECK(r == 0 && xhci_halt(&X) == 0 && M.cmd == XHCI_CMD_INTE); xhci_core_teardown(&X);
    c = C(); c.run = -1; r = run_setup(&c); CHECK(r == 0 && xhci_start(&X) < 0 && log_lines == 2); xhci_core_teardown(&X);

#ifdef XHCI_TEST_NOPORT
    /* built without the port slice (weak defaults): init must fail loudly, not report a working controller */
    c = C(); model_init(&c); arena_reset(); order[0] = 0; log_lines = 0; memset(&X, 0, sizeof X);
    X.hw = &HW; X.mmio_len = M.len;
    CHECK(xhci_bringup(&X) < 0 && strstr(log_last, "port layer") != NULL && live_blocks() == 0 && X.state == XHCI_ST_FAILED);
    CHECK(strcmp(order, "IF") == 0 || strcmp(order, "IFF") == 0);
    free(arena);
    printf("test_xhci_core (no port slice): %d checks, %d failures (MOCK)\n", checks, fails);
    return fails ? 1 : 0;
#endif
    /* 13b. teardown of a controller that will not stop must not free memory its DCBAAP still points at */
    c = C(); r = run_setup(&c);
    CHECK(r == 0 && xhci_start(&X) == 0);
    M.halt_steps = -1; M.hch_stuck = 1; log_lines = 0;       /* RS cannot be cleared and even HCRST leaves HCH clear */
    xhci_core_teardown(&X);
    CHECK(live_blocks() == 1 && log_lines == 2 && strstr(log_last, "leaking") != NULL);   /* halt line, then the leak line */
    CHECK(M.reg[OPR(XHCI_OP_DCBAAP) / 4] != 0);               /* nothing was cleared behind its back either */
    CHECK(X.dcbaa == NULL && X.state == XHCI_ST_NONE);        /* but the driver forgets the pointers: no double free */
    c = C(); r = run_setup(&c);
    CHECK(r == 0 && xhci_start(&X) == 0);
    M.halt_steps = -1; log_lines = 0;                         /* RS stuck, but HCRST works: stop it that way, then free */
    xhci_core_teardown(&X);
    CHECK(live_blocks() == 0 && bad_free == 0 && M.hch == 1 && M.reg[OPR(XHCI_OP_DCBAAP) / 4] == 0);

    /* 14. bring-up and shutdown order: rings before RS, enumerate after RS, ports freed before rings */
    c = C(); model_init(&c); arena_reset(); order[0] = 0; log_lines = 0; memset(&X, 0, sizeof X);
    X.hw = &HW; X.mmio_len = M.len;
    CHECK(xhci_bringup(&X) == 0 && strcmp(order, "IE") == 0 && X.state == XHCI_ST_RUNNING && M.hch == 0);
    order[0] = 0; xhci_shutdown(&X);
    CHECK(strcmp(order, "PF") == 0 && live_blocks() == 0 && bad_free == 0 && X.state == XHCI_ST_NONE && M.hch == 1);
    order[0] = 0; xhci_shutdown(&X); CHECK(order[0] == 0);                    /* idempotent, nothing called twice */
    /* 14b. enumeration status contract: failed devices are reported but the controller stays up; -1 fails init */
    c = C(); model_init(&c); arena_reset(); order[0] = 0; enum_rc = 2; log_lines = 0; memset(&X, 0, sizeof X);
    X.hw = &HW; X.mmio_len = M.len;
    r = xhci_bringup(&X);
    CHECK(r == AX_XHCI_E_ENUM && X.state == XHCI_ST_RUNNING && X.init_rc == AX_XHCI_E_ENUM && M.hch == 0 && strstr(log_last, "failed to enumerate"));
    CHECK(strcmp(order, "IE") == 0 && live_blocks() == 1);                    /* nothing torn down */
    xhci_shutdown(&X); CHECK(live_blocks() == 0);
    c = C(); model_init(&c); arena_reset(); order[0] = 0; enum_rc = 0; memset(&X, 0, sizeof X);
    X.hw = &HW; X.mmio_len = M.len; r = xhci_bringup(&X);
    CHECK(r == AX_XHCI_OK && X.init_rc == AX_XHCI_OK); xhci_shutdown(&X);     /* 0 failures (also: no device attached) */
    c = C(); model_init(&c); arena_reset(); order[0] = 0; enum_rc = -1; memset(&X, 0, sizeof X);
    X.hw = &HW; X.mmio_len = M.len; r = xhci_bringup(&X);
    CHECK(r < 0 && r != AX_XHCI_E_ENUM && X.state == XHCI_ST_FAILED && live_blocks() == 0 && strcmp(order, "IEPF") == 0);
    enum_rc = 0;

    c = C(); c.run = -1; model_init(&c); arena_reset(); order[0] = 0; log_lines = 0; memset(&X, 0, sizeof X);
    X.hw = &HW; X.mmio_len = M.len;
    CHECK(xhci_bringup(&X) < 0 && strcmp(order, "IPF") == 0 && live_blocks() == 0 && X.state == XHCI_ST_FAILED);
    c = C(); model_init(&c); arena_reset(); order[0] = 0; rings_fail = 1; memset(&X, 0, sizeof X);
    X.hw = &HW; X.mmio_len = M.len;
    CHECK(xhci_bringup(&X) < 0 && strcmp(order, "I") == 0 && live_blocks() == 0); rings_fail = 0;

    free(arena);
    printf("test_xhci_core: %d checks, %d failures (MOCK)\n", checks, fails);
    return fails ? 1 : 0;
}
