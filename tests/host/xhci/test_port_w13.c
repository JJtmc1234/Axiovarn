/* SPDX-License-Identifier: MIT */
/* (credit: review scenarios by L01-W13, agents/L01-W13/T031-ABORT/w13_port_review_t031c.c; shims copied shims from W07 test_port_fx.c, review tests by L01-W13) AXSRC: kernel/drivers/usb/xhci_core.c kernel/drivers/usb/xhci_ring.c kernel/drivers/usb/xhci_port.c */
/* AXFLAGS: -Ikernel/drivers/usb -Wno-unused-parameter -Wl,--wrap=xhci_cmd_submit -Wl,--wrap=xhci_cmd_abort */
/* MOCK: xhci_port.c (W07) running on the real xhci_core.c (W05) and xhci_ring.c (W06) against W08's fake xHCI
 * (fakexhci.c, written from the spec, not from this driver). The fake is software, not hardware.
 * Built by tests/host/xhci/run.sh. Guest memory: host memory with phys == virt below 4 GiB. */
#include "fakexhci.h"
#include "fbtest.h"
#include <ax/xhci.h>
#include <ax/dma.h>
#include <ax/log.h>
#include "xhci_core.h"
#include "xhci_ring.h"
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

/* ---- shims for the kernel names the three sources use ---- */
static struct fakexhci *FX_CUR;
static int ncmd, eval_seen; static u32 cmd_ctl[64]; static u64 cmd_param[64]; static uint8_t eval_in[3 * 64];
static int dead_cmds;   /* commands handed to the ring layer while USBSTS shows HCH/HSE, see __wrap_xhci_cmd_submit */
static int n_warn, n_info; static char last_warn[256]; static int hse_after_info;   /* arm: HSE right after the next INFO line */
static int n_dead_lines; static char last_dead[256];   /* W06's one line per controller death goes through printk */
void printk(const char *f, ...)
{
	char b[256]; va_list ap;
	va_start(ap, f); vsnprintf(b, sizeof b, f, ap); va_end(ap);
	if (strstr(b, "xhci: controller ")) { n_dead_lines++; snprintf(last_dead, sizeof last_dead, "%s", b); }
}
void ax_log(int level, const char *fmt, ...)
{
	va_list ap; char b[256];
	va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
	if (level <= AX_LOG_WARN) { n_warn++; snprintf(last_warn, sizeof last_warn, "%s", b); } else n_info++;
	if (hse_after_info && level > AX_LOG_WARN) { hse_after_info = 0; fx_fault(FX_CUR, FX_F_HSE, 0, 0); }
	if (getenv("XHCI_TEST_VERBOSE")) printf("    log[%d] %s\n", level, b);
}
void ax_udelay(uint32_t us) { if (FX_CUR) fx_advance(FX_CUR, us); }
void ax_mmio_unmap(void *v, size_t l) { (void)v; (void)l; }
const struct ax_pci_dev *ax_pci_find_class(u32 c, u32 m, int n) { (void)c; (void)m; (void)n; return NULL; }
int ax_pci_enable(const struct ax_pci_dev *d, u16 b) { (void)d; (void)b; return 0; }
void *ax_pci_map_bar(const struct ax_pci_dev *d, int b) { (void)d; (void)b; return NULL; }
uint64_t ax_phys_to_bus(uint64_t p) { return p; }
void *ax_kzalloc(size_t n) { return calloc(1, n); }
void ax_kfree(void *p) { free(p); }

#define ARENA (8u << 20)
static int nflag_calls, noflag_calls; static uint8_t *arena; static size_t used; static int live, bad_free;
static struct blk { void *v; size_t sz; int live; } blks[128]; static int nblk;
void *ax_dma_alloc_flags(size_t size, size_t align, uint32_t flags, uint64_t *phys)
{
	size_t off = (used + 65535) & ~(size_t)65535, rounded = (size + 4095) & ~(size_t)4095;
	(void)align; nflag_calls++; if (!(flags & AX_DMA_32BIT)) noflag_calls++;
	if (off + rounded > ARENA || nblk >= 128) return NULL;
	used = off + rounded; memset(arena + off, 0, size);
	blks[nblk++] = (struct blk){ arena + off, size, 1 }; live++;
	*phys = (uint64_t)(uintptr_t)(arena + off);
	return arena + off;
}
void *ax_dma_alloc(size_t s, size_t a, uint64_t *p) { return ax_dma_alloc_flags(s, a, 0, p); }
void ax_dma_free(void *v, size_t size)
{
	int i;
	for (i = 0; i < nblk; i++) if (blks[i].v == v && blks[i].live) { if (blks[i].sz != size) bad_free++; blks[i].live = 0; live--; return; }
	bad_free++;
}

/* W07 hook, not yet declared in W05's xhci_core.h (finding): frees what enumeration holds. */
void xhci_ports_free(struct ax_xhci *x);

static struct ax_xhci X; static struct ax_xhci_hw HW, HW_ORIG;
/* Fault trigger on the register interface: after the Nth write to doorbell 0 (command) or to any slot doorbell has
 * been forwarded to the fake (the command/transfer then completes normally), set Host System Error. */
static int trig_db0_n, trig_slot_n, seen_db0, seen_slot;
static void hw_write(void *ctx, uint32_t off, uint8_t w, uint64_t val)
{
	HW_ORIG.write(ctx, off, w, val);
	if (X.db_off && off == X.db_off) { seen_db0++; if (trig_db0_n && seen_db0 == trig_db0_n) fx_fault(FX_CUR, FX_F_HSE, 0, 0); }
	else if (X.db_off && off > X.db_off && off < X.db_off + 4u * 256) { seen_slot++; if (trig_slot_n && seen_slot == trig_slot_n) fx_fault(FX_CUR, FX_F_HSE, 0, 0); }
} static struct fx_cfg CFG; static int up;
static const uint8_t KBD[18] = { 18, 1, 0x00, 0x02, 0, 0, 0, 64, 0x6d, 0x04, 0x2b, 0xc5, 0x10, 0x03, 1, 2, 0, 1 };
static uint8_t desc_for(uint8_t mps0, uint8_t cls, uint16_t vid, uint16_t pid, uint8_t *d)
{
	memcpy(d, KBD, 18); d[7] = mps0; d[4] = cls; d[8] = (uint8_t)vid; d[9] = (uint8_t)(vid >> 8); d[10] = (uint8_t)pid; d[11] = (uint8_t)(pid >> 8);
	return 18;
}
static void world(const struct fx_cfg *cfg)
{
	FX_CUR = NULL; used = 0; live = 0; bad_free = 0; nblk = 0; memset(blks, 0, sizeof blks); n_warn = n_info = 0; n_dead_lines = 0; up = 0;
	FX_CUR = fx_new(cfg); fx_set_phys_map(FX_CUR, fx_phys_identity, NULL);
	HW_ORIG = fx_hw(FX_CUR); HW = HW_ORIG; HW.write = hw_write; trig_db0_n = trig_slot_n = seen_db0 = seen_slot = dead_cmds = 0;
	memset(&X, 0, sizeof X); X.hw = &HW; X.mmio_len = 0x10000;
}
/* bring the controller up with whatever is attached; returns xhci_bringup's result */
/* Every command the driver hands to W06's ring layer is seen here. W06's xhci_cmd refuses a dead controller itself,
 * so a command that reaches it while USBSTS shows HCH/HSE means OUR check before the command did not run: that is
 * counted here and asserted zero, which tests xhci_port.c's own health check independently of W06's gate. */
static int dead_cmds;
int __real_xhci_cmd_submit(struct ax_xhci *x, u64 param, u32 status, u32 control, struct xhci_cmd_result *res, u32 timeout_ms);
int __real_xhci_cmd_abort(struct ax_xhci *x);
int __wrap_xhci_cmd_abort(struct ax_xhci *x) { return __real_xhci_cmd_abort(x); }   /* pass-through: the link flags wrap it for test_port_fx.c */
int __wrap_xhci_cmd_submit(struct ax_xhci *x, u64 param, u32 status, u32 control, struct xhci_cmd_result *res, u32 timeout_ms)
{
	if (FX_CUR && (fx_peek_op(FX_CUR, 4) & 0x5u)) dead_cmds++;   /* USBSTS.HCH | HSE */
	if (ncmd < 64) {
		cmd_ctl[ncmd] = control; cmd_param[ncmd] = param;
		if (XHCI_TRB_TYPE(control) == XHCI_CMD_EVAL_CTX && param) { memcpy(eval_in, (void *)(uintptr_t)param, 3 * 64); eval_seen++; }
		ncmd++;
	}
	return __real_xhci_cmd_submit(x, param, status, control, res, timeout_ms);
}
static int er;   /* last xhci_enumerate_ports() result */
static int last_bring;   /* raw xhci_bringup result: 0, or AX_XHCI_E_ENUM (-3) when attached devices failed (controller keeps running) */
static int bring(void)
{
	int r = xhci_bringup(&X);
	last_bring = r; up = (r == 0 || r == -3);
	return r == -3 ? 0 : r;
}
static void done(void)
{
	if (up) { xhci_ports_free(&X); xhci_rings_free(&X); }
	xhci_core_teardown(&X); fx_free(FX_CUR); FX_CUR = NULL;
}
static void clean(void)
{
	const struct fx_stats *st = fx_get_stats(FX_CUR);
	CHECK_EQ(st->bad_width, 0); CHECK_EQ(st->bad_offset, 0); CHECK_EQ(st->violations, 0);
	CHECK_EQ(st->port_disable_writes, 0);
	if (st->violations) printf("  model: %s\n", fx_violation(FX_CUR, 0));
}
static void stat_dbg(const char *w) { const struct fx_stats *st = fx_get_stats(FX_CUR); if (getenv("XHCI_TEST_VERBOSE")) printf("    stats[%s] cmds_done=%llu xfers_done=%llu\n", w, (unsigned long long)st->cmds_done, (unsigned long long)st->xfers_done); }
#define SUITE(n) printf("MOCK TEST %s (fake xHCI model, not hardware)\n", n)
#define NOINFO(n) do { struct ax_usb_devinfo _d; CHECK_EQ(ax_xhci_dev_info((n), &_d), -1); } while (0)

/* ---- W13 review scenarios ---- */
static uint64_t (*rd_inner)(void *, uint32_t, uint8_t); static uint32_t hide_ccs_until_us;
static uint64_t late_read(void *ctx, uint32_t off, uint8_t w)
{
	uint64_t v = rd_inner(ctx, off, w);
	if (hide_ccs_until_us && off >= X.op_off + 0x400 && off < X.op_off + 0x400 + 0x10u * 8 && ((off - X.op_off - 0x400) % 16) == 0 &&
	    fx_now_us(FX_CUR) < hide_ccs_until_us)
		v &= ~(uint64_t)(0x1u | 0x2u | (0xFu << 10));      /* no connection yet: CCS, PED and speed read 0 */
	return v;
}

static void (*w13_wr_inner)(void *, uint32_t, uint8_t, uint64_t); static int w13_db0, w13_arm_at;
static void w13_wr(void *ctx, uint32_t off, uint8_t w, uint64_t v)
{
	if (X.db_off && off == X.db_off && ++w13_db0 == w13_arm_at) fx_fault(FX_CUR, FX_F_NO_CMD_EVENT, 0, 1);
	w13_wr_inner(ctx, off, w, v);
}

/* P1: a controller without 64-bit addressing needs every DMA block below 4 GiB (AX_DMA_32BIT) */
static void t_p1_dma32(void)
{
	uint8_t desc[18]; struct ax_usb_devinfo d;
	SUITE("P1 AC64=0: every DMA allocation must carry AX_DMA_32BIT");
	fx_cfg_default(&CFG); CFG.ac64 = 0; world(&CFG); nflag_calls = noflag_calls = 0;
	desc_for(64, 0, 1, 2, desc); fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc);
	CHECK_EQ(bring(), 0); CHECK_EQ(ax_xhci_dev_info(0, &d), 0); CHECK(nflag_calls > 0);
	if (noflag_calls) printf("  P1: %d of %d DMA allocations had no AX_DMA_32BIT\n", noflag_calls, nflag_calls);
	CHECK_EQ(noflag_calls, 0);
	clean(); done();
}

/* P2: Address Device completion lost: the slot is still addressed in the controller, the driver frees the contexts */
static void t_p2_slot_leak(void)
{
	uint8_t desc[18]; int s, base_live;
	fx_cfg_default(&CFG); world(&CFG); CHECK_EQ(bring(), 0); base_live = live; done();      /* blocks the core and rings own */
	SUITE("P2 lost Address Device completion: contexts must not be freed while the slot is live");
	fx_cfg_default(&CFG); world(&CFG); desc_for(64, 0, 1, 2, desc); fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc);
	/* swallow the 2nd command event (Address Device, it still executes); Enable Slot is the 1st */
	w13_wr_inner = HW.write; HW.write = w13_wr; w13_db0 = 0; w13_arm_at = 2;
	CHECK_EQ(bring() <= 0, 1);
	for (s = 1; s <= 8; s++) if (fx_slot_enabled(FX_CUR, s)) break;
	if (s <= 8) {
		/* the slot is still live in the controller: either its memory is kept, or the controller is halted with DCBAAP cleared */
		int halted = (fx_peek_op(FX_CUR, 4) & 1) != 0 && fx_peek_op(FX_CUR, 0x30) == 0 && fx_peek_op(FX_CUR, 0x34) == 0;
		printf("  P2: slot %d still enabled in the controller, %d DMA blocks live (core+rings own %d), controller halted with DCBAAP=0: %d\n", s, live, base_live, halted);
		CHECK(live > base_live || halted);
	} else printf("  P2: the driver aborted the command, sent Disable Slot and the slot is gone from the controller (W07 t031d)\n");
	clean(); done();
}

/* P3: device whose connection shows up late (real controllers need up to ~100 ms after reset) */
static void t_p3_late_ccs(void)
{
	uint8_t desc[18]; struct ax_usb_devinfo d;
	SUITE("P3 device connects 80 ms after controller start: still found");
	fx_cfg_default(&CFG); world(&CFG); desc_for(64, 0, 5, 6, desc); fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc);
	rd_inner = HW.read; HW.read = late_read; hide_ccs_until_us = 80000;
	CHECK_EQ(bring(), 0);
	CHECK_EQ(ax_xhci_dev_info(0, &d), 0);
	hide_ccs_until_us = 0; clean(); done();
}

/* K: field-level expectations from the fake's decode (independent of the driver) */
static void t_k_fields(void)
{
	struct ax_usb_devinfo d; uint8_t desc[18]; const struct fx_addr_record *a; int cs;
	for (cs = 0; cs < 2; cs++) {
		SUITE("K fields: FS device with bMaxPacketSize0 64 gets Evaluate Context, contexts well formed");
		fx_cfg_default(&CFG); CFG.ctx64 = cs; world(&CFG);
		desc_for(64, 0, 0x1111, 0x2222, desc); fx_port_attach(FX_CUR, 1, FX_SPEED_FULL, desc);
		desc_for(16, 7, 0x3333, 0x4444, desc); fx_port_attach(FX_CUR, 2, FX_SPEED_FULL, desc);
		desc_for(8, 3, 0x5555, 0x6666, desc);  fx_port_attach(FX_CUR, 3, FX_SPEED_LOW, desc);
		CHECK_EQ(bring(), 0); CHECK_EQ(n_warn, 0);
		CHECK_EQ(ax_xhci_dev_info(0, &d), 0); CHECK_EQ(d.speed, 1); CHECK_EQ(d.max_packet0, 64); CHECK_EQ(d.vendor, 0x1111); CHECK_EQ(d.product, 0x2222);
		CHECK_EQ(ax_xhci_dev_info(1, &d), 0); CHECK_EQ(d.max_packet0, 16); CHECK_EQ(d.dev_class, 7); CHECK_EQ(d.vendor, 0x3333); CHECK_EQ(d.product, 0x4444);
		CHECK_EQ(ax_xhci_dev_info(2, &d), 0); CHECK_EQ(d.max_packet0, 8); CHECK_EQ(d.speed, 2);
		a = fx_addr_get(FX_CUR, 0); CHECK(a != NULL);
		if (a) { CHECK_EQ(a->max_packet, 8); CHECK_EQ(a->speed, 1); CHECK_EQ(a->bsr, 0); CHECK_EQ(a->root_hub_port, 1); CHECK_EQ(a->context_entries, 1); CHECK_EQ(a->cerr, 3); CHECK_EQ(a->ep_type, 4); CHECK_EQ(a->add_flags, 3); CHECK_EQ(a->drop_flags, 0); CHECK_EQ(a->dcs, 1); }
		clean(); done(); CHECK_EQ(live, 0);
	}
}

/* K2 wire-level expectations from the xHCI spec, checked on the guest memory the driver produced */
static void t_k2_wire(int cs64)
{
	struct ax_usb_devinfo d; uint8_t desc[18]; const struct fx_addr_record *a; int i, k, found;
	u32 cs = cs64 ? 64 : 32;
	printf("MOCK TEST K2 wire format, %u-byte contexts (fake xHCI model, not hardware)\n", cs);
	fx_cfg_default(&CFG); CFG.ctx64 = cs64; CFG.scratchpads = 4; world(&CFG); ncmd = eval_seen = 0;
	desc_for(64, 0x09, 0x1111, 0x2222, desc); desc[5] = 0x55; desc[6] = 0x66; fx_port_attach(FX_CUR, 1, FX_SPEED_FULL, desc);
	desc_for(9, 0x0e, 0x3333, 0x4444, desc); desc[5] = 0x77; desc[6] = 0x88; fx_port_attach(FX_CUR, 2, FX_SPEED_SUPER, desc);
	CHECK_EQ(bring(), 0); CHECK_EQ(n_warn, 0);
	CHECK_EQ(ax_xhci_dev_info(0, &d), 0); CHECK_EQ(d.dev_class, 9); CHECK_EQ(d.dev_subclass, 0x55); CHECK_EQ(d.dev_protocol, 0x66); CHECK(fx_slot_state(FX_CUR, d.slot_id) == 2);
	{ int s0 = d.slot_id; CHECK_EQ(ax_xhci_dev_info(1, &d), 0); CHECK_EQ(d.dev_subclass, 0x77); CHECK_EQ(d.dev_protocol, 0x88); CHECK(d.slot_id != s0 && fx_slot_state(FX_CUR, d.slot_id) == 2); }
	/* DCBAA[slot] points to an allocation big enough for a 32-entry device context; input context for 33 entries was allocated */
	for (i = 1; i <= 2; i++) {
		found = 0;
		for (k = 0; k < nblk; k++) if (blks[k].live && (uint64_t)(uintptr_t)blks[k].v == X.dcbaa[ax_xhci_dev_info(i - 1, &d) == 0 ? d.slot_id : 0] && blks[k].sz >= 32u * cs) found = 1;
		CHECK(found);
	}
	{ int big33 = 0; for (k = 0; k < nblk; k++) if (blks[k].live || blks[k].sz) if (blks[k].sz >= 33u * cs && blks[k].sz < 4096) big33 = 1; CHECK(big33); }
	/* EP0 ring of the first device: TD 1 = TRBs 0..2, TD 2 = TRBs 3..5 (8 then 18 byte GET_DESCRIPTOR) */
	a = fx_addr_get(FX_CUR, 0); CHECK(a != NULL);
	if (a) {
		volatile struct xhci_trb *t = (volatile struct xhci_trb *)(uintptr_t)a->tr_dequeue; int td;
		for (td = 0; td < 2; td++, t += 3) {
			u32 len = td ? 18 : 8;
			CHECK_EQ(XHCI_TRB_TYPE(t[0].control), 2); CHECK(t[0].control & (1u << 6)); CHECK_EQ((t[0].control >> 16) & 3, 3); CHECK_EQ(t[0].status & 0x1FFFF, 8);
			CHECK_EQ(t[0].param_lo & 0xFF, 0x80); CHECK_EQ((t[0].param_lo >> 8) & 0xFF, 6); CHECK_EQ((t[0].param_lo >> 16) & 0xFFFF, 0x0100); CHECK_EQ(t[0].param_hi & 0xFFFF, 0); CHECK_EQ(t[0].param_hi >> 16, len);
			CHECK_EQ(XHCI_TRB_TYPE(t[1].control), 3); CHECK(t[1].control & (1u << 16)); CHECK(t[1].control & (1u << 5)); CHECK(t[1].control & (1u << 2)); CHECK_EQ(t[1].status & 0x1FFFF, len);
			CHECK_EQ(XHCI_TRB_TYPE(t[2].control), 4); CHECK_EQ(t[2].control & (1u << 16), 0); CHECK(t[2].control & (1u << 5));
		}
	}
	/* the FS device with bMaxPacketSize0 64 was fixed with Evaluate Context (never Configure Endpoint), EP0 only, new size 64 */
	{ int ev = 0, cfgep = 0; for (i = 0; i < ncmd; i++) { u32 t = XHCI_TRB_TYPE(cmd_ctl[i]); if (t == XHCI_CMD_EVAL_CTX) ev++; if (t == XHCI_CMD_CONFIG_EP) cfgep++; }
	  CHECK_EQ(ev, 1); CHECK_EQ(cfgep, 0); CHECK_EQ(eval_seen, 1);
	  if (eval_seen) { volatile u32 *c0 = (volatile u32 *)eval_in; volatile u32 *e = (volatile u32 *)(eval_in + 2 * cs);
	    CHECK(((u32)c0[1]) & 2); CHECK_EQ(((u32)e[1]) >> 16, 64); } }
	clean(); xhci_ports_free(&X); up = 0; xhci_rings_free(&X);
	CHECK(X.dcbaa[0] != 0);                                   /* the scratchpad array pointer survives teardown of the ports */
	CHECK_EQ(ax_xhci_port_count(), 0); CHECK_EQ(ax_xhci_dev_info(0, &d), -1);
	{ int s; for (s = 1; s <= 8; s++) CHECK_EQ(X.dcbaa[s], 0); }
	xhci_ports_free(&X);                                      /* twice */
	xhci_core_teardown(&X); fx_free(FX_CUR); FX_CUR = NULL;
}

/* K3 negative bMaxPacketSize0 per speed */
static void t_k3_badmps(void)
{
	static const struct { int speed; int dm; } c[] = { { FX_SPEED_HIGH, 8 }, { FX_SPEED_HIGH, 32 }, { FX_SPEED_SUPER, 64 }, { FX_SPEED_SUPER, 8 },
		{ FX_SPEED_LOW, 16 }, { FX_SPEED_LOW, 64 }, { FX_SPEED_FULL, 4 }, { FX_SPEED_FULL, 12 } };
	uint8_t desc[18]; unsigned k;
	for (k = 0; k < sizeof c / sizeof c[0]; k++) {
		struct ax_usb_devinfo d;
		printf("MOCK TEST K3 speed %d bMaxPacketSize0 %d must be refused (fake xHCI model, not hardware)\n", c[k].speed, c[k].dm);
		fx_cfg_default(&CFG); world(&CFG); desc_for((uint8_t)c[k].dm, 0, 1, 2, desc); fx_port_attach(FX_CUR, 1, (enum fx_speed)c[k].speed, desc);
		CHECK_EQ(bring(), 0); CHECK_EQ(ax_xhci_dev_info(0, &d), -1); CHECK_EQ(n_warn, 1);
		clean(); done(); CHECK_EQ(live, 0);
	}
}


/* P4/P5: what one broken device does to the others */
static void t_p45_isolation(void)
{
	uint8_t desc[18]; struct ax_usb_devinfo d; int ok;
	/* P5: the broken device answers Address Device with USB Transaction Error (what a dead device really produces) */
	SUITE("P5 Address Device completes with an error code for port 1: ports 2 and 3 still enumerate");
	fx_cfg_default(&CFG); world(&CFG);
	desc_for(64, 0, 1, 2, desc); fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc);
	desc_for(64, 0, 3, 4, desc); fx_port_attach(FX_CUR, 2, FX_SPEED_HIGH, desc);
	desc_for(9, 0, 5, 6, desc);  fx_port_attach(FX_CUR, 3, FX_SPEED_SUPER, desc);
	fx_script_cmd(FX_CUR, XHCI_CMD_ADDRESS_DEV, FX_CC_USB_TRANSACTION, 1);
	CHECK_EQ(bring(), 0); CHECK_EQ(ax_xhci_dev_info(0, &d), -1); CHECK_EQ(ax_xhci_dev_info(1, &d), 0); CHECK_EQ(d.vendor, 3); CHECK_EQ(ax_xhci_dev_info(2, &d), 0);
	clean(); done();
	/* P4: the Address Device completion for port 1 is lost (controller bug, or a timeout shorter than the xHC needs) */
	SUITE("P4 Address Device completion lost for port 1: ports 2 and 3 should still enumerate");
	fx_cfg_default(&CFG); world(&CFG);
	desc_for(64, 0, 1, 2, desc); fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc);
	desc_for(64, 0, 3, 4, desc); fx_port_attach(FX_CUR, 2, FX_SPEED_HIGH, desc);
	desc_for(9, 0, 5, 6, desc);  fx_port_attach(FX_CUR, 3, FX_SPEED_SUPER, desc);
	w13_wr_inner = HW.write; HW.write = w13_wr; w13_db0 = 0; w13_arm_at = 2;
	{ int rc = bring(); ok = (rc == 0 || rc == -3) && ax_xhci_dev_info(1, &d) == 0 && ax_xhci_dev_info(2, &d) == 0;
	  if (!ok) printf("  P4: init returned %d, the healthy devices on ports 2 and 3 are %s\n", rc, ax_xhci_port_count() ? "listed but unusable" : "gone with the controller"); }
	CHECK(ok);
	clean(); done();
}

static int w13_race_crca;
static void w13_wr2(void *ctx, uint32_t off, uint8_t w, uint64_t v)
{
	if (w13_race_crca && off == X.op_off + 0x18 && (v & 4)) {       /* CRCR.CA: the Enable Slot completes just before it */
		extern uint64_t xhci_pending_for_w13(struct ax_xhci *);
		uint64_t p = xhci_pending_for_w13(&X); uint32_t ev[4];
		w13_race_crca = 0;
		ev[0] = (uint32_t)p; ev[1] = (uint32_t)(p >> 32); ev[2] = 1u << 24; ev[3] = (33u << 10) | (1u << 24);
		fx_inject_event_valid(FX_CUR, ev);
		ev[2] = 24u << 24; ev[3] = 33u << 10; fx_inject_event_valid(FX_CUR, ev);
	}
	w13_wr_inner(ctx, off, w, v);
}
static int leaked_slots(void)
{
	int s, n = 0, i; struct ax_usb_devinfo d;
	for (s = 1; s <= 8; s++) if (fx_slot_enabled(FX_CUR, s)) { int own = 0; for (i = 0; i < ax_xhci_port_count(); i++) if (ax_xhci_dev_info(i, &d) == 0 && d.slot_id == s) own = 1; if (!own) n++; }
	return n;
}
static void t_s_abort_use(void)
{
	uint8_t desc[18]; struct ax_usb_devinfo d; int k, rc;
	for (k = 0; k < 2; k++) {
		SUITE(k ? "S2 Enable Slot completes in the CA window: slot leak and ports 2, 3" : "S1 Enable Slot event lost (executed): ports 2, 3 and slot leak");
		fx_cfg_default(&CFG); world(&CFG);
		desc_for(64, 0, 1, 2, desc); fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc);
		desc_for(64, 0, 3, 4, desc); fx_port_attach(FX_CUR, 2, FX_SPEED_HIGH, desc);
		desc_for(9, 0, 5, 6, desc);  fx_port_attach(FX_CUR, 3, FX_SPEED_SUPER, desc);
		w13_wr_inner = HW.write; HW.write = k ? w13_wr2 : w13_wr; w13_db0 = 0; w13_arm_at = 1;
		if (k) { w13_race_crca = 1; fx_fault(FX_CUR, FX_F_NO_CMD_EVENT, 0, 1); }
		rc = bring();
		printf("  init %d, devices on ports 2/3: %d/%d, controller-enabled slots nobody owns: %d\n", rc, ax_xhci_dev_info(1, &d) == 0, ax_xhci_dev_info(2, &d) == 0, leaked_slots());
		CHECK(ax_xhci_dev_info(1, &d) == 0 && ax_xhci_dev_info(2, &d) == 0);
		/* S1 (k=0): the Enable Slot executed and its event is lost, so its slot id is unknowable: one unowned slot stays, by
		 * design and with a log line. S2 (k=1): the completion shows up at the abort, the id is used, nothing leaks. */
		CHECK_EQ(leaked_slots(), k ? 0 : 1);
		clean(); done();
	}
}

int main(void)
{
	FBT_BEGIN("xhci_port review (W13)");
	arena = mmap(NULL, ARENA, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
	CHECK(arena != MAP_FAILED);
	t_k_fields();
	t_k2_wire(0); t_k2_wire(1); t_k3_badmps();
	t_p1_dma32();
	t_p2_slot_leak();
	t_p3_late_ccs();
	t_p45_isolation();
	t_s_abort_use();
	return FBT_END();
}
#include "../../../kernel/drivers/usb/xhci_ring.h"
uint64_t xhci_pending_for_w13(struct ax_xhci *x) { return XHCI_RINGS(x)->cmd_pending_phys; }
