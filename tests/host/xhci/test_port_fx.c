/* SPDX-License-Identifier: MIT */
/* AXSRC: kernel/drivers/usb/xhci_core.c kernel/drivers/usb/xhci_ring.c kernel/drivers/usb/xhci_port.c */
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
static int abort_force, abort_force_rc, abort_calls;   /* see __wrap_xhci_cmd_abort */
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
static int nflag_calls, noflag_calls;   /* allocations seen / without AX_DMA_32BIT (counted by the mock) */
static uint8_t *arena; static size_t used; static int live, bad_free;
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
static uint64_t dcbaa1_at_db0;   /* DCBAA[1] at the last doorbell-0 write */
static int trig_db0_n, trig_slot_n, seen_db0, seen_slot;
static int stuck_db0_n, late_db0_n, at_ca_db0_n, no_event_db0_n;   /* arm FX_F_CMD_STUCK / post a late command completion BEFORE the Nth doorbell-0 write */
static void hw_write(void *ctx, uint32_t off, uint8_t w, uint64_t val)
{
	if (X.db_off && off == X.db_off) {
		if (stuck_db0_n && seen_db0 + 1 == stuck_db0_n) fx_fault(FX_CUR, FX_F_CMD_STUCK, 0, 1);
		if (at_ca_db0_n && seen_db0 + 1 == at_ca_db0_n) fx_fault(FX_CUR, FX_F_CMD_EVENT_AT_CA, 0, 1);
		if (no_event_db0_n && seen_db0 + 1 == no_event_db0_n) fx_fault(FX_CUR, FX_F_NO_CMD_EVENT, 0, 1);
		if (late_db0_n && seen_db0 + 1 == late_db0_n) {
			uint32_t ev[4] = { 0xdead0000u, 0, (FX_CC_CMD_ABORTED << 24), (FX_TRB_EV_CMD_COMPLETION << 10) };
			(void)fx_inject_event_valid(FX_CUR, ev);   /* a late completion for a TRB that is no longer pending */
		}
	}
	HW_ORIG.write(ctx, off, w, val);
	if (X.db_off && off == X.db_off && X.dcbaa) dcbaa1_at_db0 = X.dcbaa[1];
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
	HW_ORIG = fx_hw(FX_CUR); HW = HW_ORIG; HW.write = hw_write; trig_db0_n = trig_slot_n = seen_db0 = seen_slot = dead_cmds = stuck_db0_n = late_db0_n = at_ca_db0_n = no_event_db0_n = 0; abort_force = abort_calls = 0;
	memset(&X, 0, sizeof X); X.hw = &HW; X.mmio_len = 0x10000;
}
/* bring the controller up with whatever is attached; returns xhci_bringup's result */
/* Every command the driver hands to W06's ring layer is seen here. W06's xhci_cmd refuses a dead controller itself,
 * so a command that reaches it while USBSTS shows HCH/HSE means OUR check before the command did not run: that is
 * counted here and asserted zero, which tests xhci_port.c's own health check independently of W06's gate. */
static int dead_cmds;
int __real_xhci_cmd_submit(struct ax_xhci *x, u64 param, u32 status, u32 control, struct xhci_cmd_result *res, u32 timeout_ms);
int __wrap_xhci_cmd_submit(struct ax_xhci *x, u64 param, u32 status, u32 control, struct xhci_cmd_result *res, u32 timeout_ms)
{
	if (FX_CUR && (fx_peek_op(FX_CUR, 4) & 0x5u)) dead_cmds++;   /* USBSTS.HCH | HSE */
	return __real_xhci_cmd_submit(x, param, status, control, res, timeout_ms);
}
/* xhci_cmd_abort is wrapped so a test can make the abort itself fail (the fake cannot model a CRR that never clears). */
int __real_xhci_cmd_abort(struct ax_xhci *x);
int __wrap_xhci_cmd_abort(struct ax_xhci *x)
{
	abort_calls++;
	if (abort_force) return abort_force_rc;
	return __real_xhci_cmd_abort(x);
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

static void t_no_device(void)
{
	SUITE("no device attached"); fx_cfg_default(&CFG); world(&CFG);
	CHECK_EQ(bring(), 0); stat_dbg("none"); CHECK_EQ(ax_xhci_port_count(), 4); NOINFO(0); NOINFO(3); NOINFO(4); NOINFO(-1);
	CHECK_EQ(ax_xhci_dev_info(0, NULL), -1);
	CHECK_EQ(fx_get_stats(FX_CUR)->doorbell_slot, 0); CHECK_EQ(n_warn, 0);
	clean(); done(); CHECK_EQ(live, 0); CHECK_EQ(bad_free, 0);
}

static void t_good(int ctx64)
{
	struct ax_usb_devinfo d; uint8_t desc[18]; const struct fx_addr_record *a;
	printf("MOCK TEST good devices, %d-byte contexts (fake xHCI model, not hardware)\n", ctx64 ? 64 : 32);
	fx_cfg_default(&CFG); CFG.ctx64 = ctx64; world(&CFG);
	desc_for(64, 0, 0x046d, 0xc52b, desc); fx_port_attach(FX_CUR, 2, FX_SPEED_HIGH, desc);
	desc_for(9, 9, 0x1234, 0x5678, desc); fx_port_attach(FX_CUR, 3, FX_SPEED_SUPER, desc);
	desc_for(8, 3, 0xabcd, 0x0001, desc); fx_port_attach(FX_CUR, 4, FX_SPEED_LOW, desc);
	CHECK_EQ(bring(), 0); CHECK_EQ(n_warn, 0); stat_dbg("good3"); CHECK_EQ(fx_get_stats(FX_CUR)->cmds_done, 6); CHECK_EQ(fx_get_stats(FX_CUR)->xfers_done, 12);
	NOINFO(0);
	CHECK_EQ(ax_xhci_dev_info(1, &d), 0);
	CHECK_EQ(d.port, 2); CHECK_EQ(d.speed, 3); CHECK_EQ(d.vendor, 0x046d); CHECK_EQ(d.product, 0xc52b); CHECK_EQ(d.dev_class, 0);
	CHECK_EQ(d.max_packet0, 64); CHECK(d.valid); CHECK(d.slot_id >= 1 && d.slot_id <= 8);
	CHECK_EQ(fx_slot_state(FX_CUR, d.slot_id), 2);                   /* addressed */
	CHECK_EQ(ax_xhci_dev_info(2, &d), 0); CHECK_EQ(d.speed, 4); CHECK_EQ(d.vendor, 0x1234); CHECK_EQ(d.dev_class, 9); CHECK_EQ(d.max_packet0, 9);
	CHECK_EQ(ax_xhci_dev_info(3, &d), 0); CHECK_EQ(d.speed, 2); CHECK_EQ(d.product, 1); CHECK_EQ(d.dev_class, 3);
	CHECK_EQ(fx_addr_count(FX_CUR), 3);
	a = fx_addr_get(FX_CUR, 0);
	CHECK(a != NULL);
	if (a) {
		CHECK_EQ(a->root_hub_port, 2); CHECK_EQ(a->speed, 3); CHECK_EQ(a->route_string, 0); CHECK_EQ(a->context_entries, 1);
		CHECK_EQ(a->ep_type, 4); CHECK_EQ(a->cerr, 3); CHECK_EQ(a->max_packet, 64); CHECK_EQ(a->dcs, 1);
		CHECK_EQ(a->add_flags, 3); CHECK_EQ(a->drop_flags, 0); CHECK_EQ(a->bsr, 0); CHECK_EQ(a->result, FX_CC_SUCCESS);
		CHECK(a->tr_dequeue != 0);
	}
	a = fx_addr_get(FX_CUR, 1); if (a) { CHECK_EQ(a->root_hub_port, 3); CHECK_EQ(a->speed, 4); CHECK_EQ(a->max_packet, 512); }
	a = fx_addr_get(FX_CUR, 2); if (a) { CHECK_EQ(a->root_hub_port, 4); CHECK_EQ(a->speed, 2); CHECK_EQ(a->max_packet, 8); }
	clean(); done(); CHECK_EQ(live, 0); CHECK_EQ(bad_free, 0);   /* teardown frees every ring and context */
}

static void t_reset(void)
{
	uint8_t desc[18]; int k, modes[4] = { FX_PR_NEVER, FX_PR_FAIL, FX_PR_NOPED, FX_PR_BADPLS };
	for (k = 0; k < 4; k++) {
		printf("MOCK TEST port reset mode %d (fake xHCI model, not hardware)\n", modes[k]);
		fx_cfg_default(&CFG); world(&CFG); desc_for(64, 0, 1, 2, desc); fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc);
		fx_port_set_reset(FX_CUR, 1, modes[k], 50000);
		CHECK_EQ(bring(), 0); NOINFO(0); CHECK_EQ(n_warn, 1);
		CHECK_EQ(fx_get_stats(FX_CUR)->cmds_done, 0);                  /* no command at all: no slot was ever enabled */
		CHECK(fx_now_us(FX_CUR) < 5000000);                            /* bounded: not an endless wait */
		clean(); done(); CHECK_EQ(live, 0);
	}
}

static void t_reset_timing_and_speed(void)
{
	struct ax_usb_devinfo d; uint8_t desc[18];
	SUITE("reset takes 30 ms (longer than the 10 ms recovery delay): the driver must wait for PRC");
	fx_cfg_default(&CFG); world(&CFG); desc_for(64, 0, 7, 8, desc); fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc);
	fx_port_set_reset(FX_CUR, 1, FX_PR_OK, 30000);
	CHECK_EQ(bring(), 0); CHECK_EQ(ax_xhci_dev_info(0, &d), 0); CHECK_EQ(d.vendor, 7); CHECK_EQ(n_warn, 0);
	clean(); done(); CHECK_EQ(live, 0);
	{
		int ids[3] = { 0, 6, 15 }, k;
		for (k = 0; k < 3; k++) {
			printf("MOCK TEST port reports speed id %d after reset (fake xHCI model, not hardware)\n", ids[k]);
			fx_cfg_default(&CFG); world(&CFG); desc_for(64, 0, 7, 8, desc); fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc);
			fx_port_set_speed_after_reset(FX_CUR, 1, ids[k]);
			CHECK_EQ(bring(), 0); NOINFO(0); CHECK_EQ(n_warn, 1); CHECK_EQ(fx_get_stats(FX_CUR)->cmds_done, 0);
			clean(); done(); CHECK_EQ(live, 0);
		}
	}
}

static void t_cmd_fail(void)
{
	uint8_t desc[18]; int k;
	struct { unsigned type; int cc; const char *name; } c[] = {
		{ FX_TRB_CMD_ENABLE_SLOT, FX_CC_NO_SLOTS, "Enable Slot cc 9" },
		{ FX_TRB_CMD_ADDRESS_DEVICE, FX_CC_USB_TRANSACTION, "Address Device cc 4" },
		{ FX_TRB_CMD_ADDRESS_DEVICE, FX_CC_CONTEXT_STATE, "Address Device cc 19" },
	};
	for (k = 0; k < 3; k++) {
		printf("MOCK TEST %s (fake xHCI model, not hardware)\n", c[k].name);
		fx_cfg_default(&CFG); world(&CFG); desc_for(64, 0, 1, 2, desc); fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc);
		fx_script_cmd(FX_CUR, c[k].type, (enum fx_cc)c[k].cc, 1);
		CHECK_EQ(bring(), 0); NOINFO(0); CHECK_EQ(n_warn, 1);
		CHECK_EQ(fx_slot_enabled(FX_CUR, 1), 0);                      /* a half-set-up slot is disabled again */
		clean(); done(); CHECK_EQ(live, 0);
	}
}

static void t_bad_slot_id(void)
{
	uint8_t desc[18]; uint8_t ids[2] = { 0, 200 }; int k;
	for (k = 0; k < 2; k++) {
		printf("MOCK TEST Enable Slot returns slot id %u (fake xHCI model, not hardware)\n", ids[k]);
		fx_cfg_default(&CFG); world(&CFG); desc_for(64, 0, 1, 2, desc); fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc);
		fx_script_slot_id_force(FX_CUR, ids[k]);
		CHECK_EQ(bring(), 0); NOINFO(0); CHECK(n_warn >= 1);
		CHECK_EQ(fx_addr_count(FX_CUR), 0);                            /* never got as far as Address Device */
		clean(); done(); CHECK_EQ(live, 0);
	}
}

static void t_short_and_stall(void)
{
	uint8_t desc[18]; int k; uint8_t lens[3] = { 4, 12, 17 };
	for (k = 0; k < 3; k++) {
		printf("MOCK TEST device sends only %u descriptor bytes (fake xHCI model, not hardware)\n", lens[k]);
		fx_cfg_default(&CFG); world(&CFG); desc_for(64, 0, 1, 2, desc); fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc);
		fx_port_set_desc_len(FX_CUR, 1, lens[k]);
		CHECK_EQ(bring(), 0); NOINFO(0); CHECK_EQ(n_warn, 1); CHECK_EQ(fx_slot_enabled(FX_CUR, 1), 0); stat_dbg("short");
		/* Enable Slot + Address Device + Disable Slot; a header shorter than 8 bytes must stop after ONE control transfer
		 * (2 events: data + status), anything longer reads again (4 events). */
		CHECK_EQ(fx_get_stats(FX_CUR)->cmds_done, 3); CHECK_EQ(fx_get_stats(FX_CUR)->xfers_done, lens[k] < 8 ? 2 : 4);
		clean(); done(); CHECK_EQ(live, 0);
	}
	{
		int n; for (n = 0; n <= 1; n++) {
			printf("MOCK TEST device stalls after %d control requests (fake xHCI model, not hardware)\n", n);
			fx_cfg_default(&CFG); world(&CFG); desc_for(64, 0, 1, 2, desc); fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc);
			fx_port_set_stall_after(FX_CUR, 1, n);
			CHECK_EQ(bring(), 0); NOINFO(0); CHECK_EQ(n_warn, 1); CHECK_EQ(fx_slot_enabled(FX_CUR, 1), 0);
			clean(); done(); CHECK_EQ(live, 0);
		}
	}
}

static void t_xfer_faults(void)
{
	uint8_t desc[18]; int k;
	struct { enum fx_fault f; uint64_t arg; const char *name; } c[] = {
		{ FX_F_NO_XFER_EVENT, 0, "transfer event never arrives" },
	};
	for (k = 0; k < 1; k++) {
		printf("MOCK TEST %s (fake xHCI model, not hardware)\n", c[k].name);
		fx_cfg_default(&CFG); world(&CFG); desc_for(64, 0, 1, 2, desc); fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc);
		CHECK_EQ(xhci_core_setup(&X), 0); CHECK_EQ(xhci_rings_init(&X, 64, 64), 0); CHECK_EQ(xhci_start(&X), 0); up = 1;
		fx_fault(FX_CUR, c[k].f, c[k].arg, 1);
		er = xhci_enumerate_ports(&X);
		NOINFO(0); CHECK(n_warn >= 1); CHECK_EQ(er, 1); CHECK_EQ(fx_slot_enabled(FX_CUR, 1), 0);
		clean(); done(); CHECK_EQ(live, 0);
	}
	printf("MOCK TEST transfer event reports a residual larger than the request (fake xHCI model, not hardware)\n");
	fx_cfg_default(&CFG); world(&CFG); desc_for(64, 0, 1, 2, desc); fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc);
	CHECK_EQ(xhci_core_setup(&X), 0); CHECK_EQ(xhci_rings_init(&X, 64, 64), 0); CHECK_EQ(xhci_start(&X), 0); up = 1;
	fx_fault(FX_CUR, FX_F_XFER_RESIDUAL, 1000, 1);
	er = xhci_enumerate_ports(&X); NOINFO(0); CHECK_EQ(n_warn, 1); CHECK_EQ(er, 1); CHECK_EQ(fx_slot_enabled(FX_CUR, 1), 0); clean(); done(); CHECK_EQ(live, 0);
	printf("MOCK TEST stale transfer event for a TRB we did not enqueue (fake xHCI model, not hardware)\n");
	fx_cfg_default(&CFG); world(&CFG); desc_for(64, 0, 1, 2, desc); fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc);
	CHECK_EQ(xhci_core_setup(&X), 0); CHECK_EQ(xhci_rings_init(&X, 64, 64), 0); CHECK_EQ(xhci_start(&X), 0); up = 1;
	{   /* slot 1 is what the fake hands out first; a transfer event for it sits in the ring before we start */
		uint32_t ev[4] = { 0xdead0000u, 0, (FX_CC_SUCCESS << 24), (FX_TRB_EV_TRANSFER << 10) | (1u << 16) | (1u << 24) };
		CHECK_EQ(fx_inject_event_valid(FX_CUR, ev), 0);
	}
	er = xhci_enumerate_ports(&X);
	NOINFO(0); CHECK_EQ(n_warn, 1); CHECK_EQ(er, 1); CHECK_EQ(fx_slot_enabled(FX_CUR, 1), 0); clean(); done(); CHECK_EQ(live, 0);
	printf("MOCK TEST transfer completion code error (fake xHCI model, not hardware)\n");
	fx_cfg_default(&CFG); world(&CFG); desc_for(64, 0, 1, 2, desc); fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc);
	CHECK_EQ(xhci_core_setup(&X), 0); CHECK_EQ(xhci_rings_init(&X, 64, 64), 0); CHECK_EQ(xhci_start(&X), 0); up = 1;
	fx_script_xfer(FX_CUR, FX_CC_USB_TRANSACTION, 1);
	er = xhci_enumerate_ports(&X); NOINFO(0); CHECK_EQ(n_warn, 1); CHECK_EQ(er, 1); clean(); done(); CHECK_EQ(live, 0);
}

static void t_hse(void)
{
	struct ax_usb_devinfo d; uint8_t desc[18]; int k;
	for (k = 0; k < 2; k++) {
		printf("MOCK TEST Host System Error %s (fake xHCI model, not hardware)\n", k ? "after the first device was enumerated" : "before enumeration");
		fx_cfg_default(&CFG); world(&CFG); desc_for(64, 0, 0x0a, 0x0b, desc);
		fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc); fx_port_attach(FX_CUR, 2, FX_SPEED_HIGH, desc); fx_port_attach(FX_CUR, 3, FX_SPEED_HIGH, desc);
		CHECK_EQ(xhci_core_setup(&X), 0); CHECK_EQ(xhci_rings_init(&X, 64, 64), 0); CHECK_EQ(xhci_start(&X), 0); up = 1;
		hse_after_info = k;
		if (!k) fx_fault(FX_CUR, FX_F_HSE, 0, 0);
		er = xhci_enumerate_ports(&X);
		hse_after_info = 0;
		CHECK_EQ(er, -1);                                                 /* controller-wide failure */
		CHECK_EQ(dead_cmds, 0);                                           /* our own check, not only W06's gate */
		CHECK_EQ(n_dead_lines, 1); CHECK_EQ(n_warn, 0);                    /* ONE line says why (W06's), none per skipped port */
		CHECK(strstr(last_dead, "host system error") != NULL);
		CHECK_EQ(fx_get_stats(FX_CUR)->cmds_done, k ? 2 : 0);            /* k=1: Enable Slot + Address Device of port 1 only */
		CHECK_EQ(ax_xhci_dev_info(0, &d), k ? 0 : -1);
		NOINFO(1); NOINFO(2);
		/* a dead controller's remaining ports are left alone: no reset (PR) was written to them */
		CHECK(!(fx_peek_portsc(FX_CUR, k ? 2 : 1) & FX_PORTSC_PED)); CHECK(!(fx_peek_portsc(FX_CUR, 3) & FX_PORTSC_PED));
		clean();                                                          /* violations == 0: no doorbell rung while halted */
		done(); CHECK_EQ(live, 0); CHECK_EQ(bad_free, 0);
	}
	{   /* HSE strikes in the middle of one port's enumeration, at each step boundary */
		struct { int db0, slot, script_addr_fail; const char *name; unsigned cmds; } c[] = {
			{ 1, 0, 0, "after Enable Slot, before Address Device", 1 },
			{ 2, 0, 0, "after Address Device, before the first descriptor read", 2 },
			{ 0, 1, 0, "after the 8-byte read, before the 18-byte read", 2 },
			{ 2, 0, 1, "after a failed Address Device (cleanup must not send Disable Slot)", 2 },
		};
		for (k = 0; k < 4; k++) {
			printf("MOCK TEST Host System Error %s (fake xHCI model, not hardware)\n", c[k].name);
			fx_cfg_default(&CFG); world(&CFG); desc_for(64, 0, 0x0a, 0x0b, desc);
			fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc); fx_port_attach(FX_CUR, 2, FX_SPEED_HIGH, desc);
			CHECK_EQ(xhci_core_setup(&X), 0); CHECK_EQ(xhci_rings_init(&X, 64, 64), 0); CHECK_EQ(xhci_start(&X), 0); up = 1;
			if (c[k].script_addr_fail) fx_script_cmd(FX_CUR, FX_TRB_CMD_ADDRESS_DEVICE, FX_CC_USB_TRANSACTION, 1);
			trig_db0_n = c[k].db0; trig_slot_n = c[k].slot; seen_db0 = seen_slot = 0;
			er = xhci_enumerate_ports(&X);
			CHECK_EQ(er, -1); CHECK_EQ(dead_cmds, 0);
			CHECK_EQ(n_dead_lines, 1); CHECK_EQ(n_warn, c[k].script_addr_fail);   /* the one HSE line (plus the scripted failure's own warning) */
			CHECK_EQ(fx_get_stats(FX_CUR)->cmds_done, c[k].cmds);
			NOINFO(0); NOINFO(1);
			clean();                                                          /* no doorbell rung while halted */
			done(); CHECK_EQ(live, 0); CHECK_EQ(bad_free, 0);
		}
	}
}

static void t_mps_update(void)
{
	struct ax_usb_devinfo d; uint8_t desc[18]; const struct fx_addr_record *a;
	SUITE("full-speed device with 16-byte EP0 packets: Evaluate Context");
	fx_cfg_default(&CFG); world(&CFG); desc_for(16, 0, 0x1111, 0x2222, desc); fx_port_attach(FX_CUR, 1, FX_SPEED_FULL, desc);
	CHECK_EQ(bring(), 0); CHECK_EQ(ax_xhci_dev_info(0, &d), 0); CHECK_EQ(d.max_packet0, 16); CHECK_EQ(d.vendor, 0x1111);
	CHECK_EQ(n_warn, 0); stat_dbg("fs16");
	CHECK_EQ(fx_get_stats(FX_CUR)->cmds_done, 3);                     /* Enable Slot, Address Device, Evaluate Context */
	CHECK_EQ(fx_get_stats(FX_CUR)->xfers_done, 4); a = fx_addr_get(FX_CUR, 0); if (a) CHECK_EQ(a->max_packet, 8);   /* default at Address Device */
	clean(); done();
	SUITE("invalid bMaxPacketSize0 for the speed");
	fx_cfg_default(&CFG); world(&CFG); desc_for(12, 0, 1, 2, desc); fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc);
	CHECK_EQ(bring(), 0); NOINFO(0); CHECK_EQ(n_warn, 1); clean(); done(); CHECK_EQ(live, 0);
}

static void t_abort(void)
{
	uint8_t desc[18]; struct ax_usb_devinfo d; int k;
	/* A command that is never executed (FX_F_CMD_STUCK) is aborted with CRCR.CA; that one port fails, the others enumerate.
	 * db0 numbering with two commands per good device: port 1 Enable=#1 Address=#2, port 2 Enable=#3 Address=#4, port 3 Enable=#5. */
	static const struct { int stuck; int late; const char *name; int bad_port; int slot_on_fake; } c[] = {
		{ 1, 0, "stuck Enable Slot on the first port", 1, 0 },
		{ 3, 0, "stuck Enable Slot on the second port", 2, 0 },
		{ 5, 0, "stuck Enable Slot on the last port", 3, 0 },
		{ 2, 0, "stuck Address Device on the first port (slot known, released)", 1, 0 },
		{ 1, 2, "late completion for the aborted command arrives after the abort", 1, 0 },
	};
	for (k = 0; k < 5; k++) {
		int p;
		printf("MOCK TEST command abort: %s (fake xHCI model, not hardware)\n", c[k].name);
		fx_cfg_default(&CFG); CFG.max_ports = 4; world(&CFG); desc_for(64, 0, 5, 6, desc);
		for (p = 1; p <= 3; p++) fx_port_attach(FX_CUR, p, FX_SPEED_HIGH, desc);
		CHECK_EQ(xhci_core_setup(&X), 0); CHECK_EQ(xhci_rings_init(&X, 64, 64), 0); CHECK_EQ(xhci_start(&X), 0); up = 1;
		stuck_db0_n = c[k].stuck; late_db0_n = c[k].late; seen_db0 = 0;
		{
			uint64_t t0 = fx_now_us(FX_CUR);
			er = xhci_enumerate_ports(&X);
			CHECK_EQ(er, 1);                                                /* exactly the one stuck port failed, scan went on */
			CHECK(fx_now_us(FX_CUR) - t0 < 3u * 1000u * 1000u);              /* one command timeout plus a fast abort */
		}
		CHECK_EQ(fx_get_stats(FX_CUR)->cmd_aborts, 1);
		for (p = 1; p <= 3; p++) {
			if (p == c[k].bad_port) NOINFO(p - 1);
			else { CHECK_EQ(ax_xhci_dev_info(p - 1, &d), 0); CHECK_EQ(d.vendor, 5); CHECK_EQ(d.port, p); }
		}
		CHECK_EQ(n_dead_lines, 0);
		if (c[k].name[6] == 'E')   /* "stuck Enable Slot ...": the possible slot leak is logged */
			CHECK(strstr(last_warn, "slot that stays allocated") != NULL);
		clean(); done(); CHECK_EQ(live, 0); CHECK_EQ(bad_free, 0);
	}
}

/* W13's scenarios S1/P4/A1 (agents/L01-W13/T031-ABORT) have the same shape as the cases below. */
static void t_abort_races(void)
{
	uint8_t desc[18]; struct ax_usb_devinfo d; int k, p;
	/* db0: port 1 Enable=#1 Address=#2, port 2 Enable=#3 Address=#4, port 3 Enable=#5.
	 * lost = command executed, event lost, idle ring: abort returns 0, port fails. at_ca = the completion shows up at the abort:
	 * abort returns XHCI_ABORT_COMPLETED and the command's result is used. */
	static const struct { int no_event, at_ca, failed, bad_port; const char *name; int err; } c[] = {
		{ 1, 0, 1, 1, "Enable Slot executed but its event is lost (idle ring): that port fails, the others enumerate" },
		{ 2, 0, 1, 1, "Address Device executed but its event is lost: that port fails (slot released), the others enumerate" },
		{ 0, 1, 0, 0, "Enable Slot completes at the abort: its slot id is used, the port enumerates" },
		{ 0, 2, 0, 0, "Address Device completes at the abort: the port enumerates" },
		{ 0, 3, 0, 0, "second port's Enable Slot completes at the abort: all ports enumerate" },
		{ 0, 1, 1, 1, "Enable Slot completes at the abort with an error code: that port fails, the others enumerate", 1 },
		{ 0, 2, 1, 1, "Address Device completes at the abort with an error code: that port fails, the others enumerate", 2 },
	};
	for (k = 0; k < 7; k++) {
		printf("MOCK TEST command abort: %s (fake xHCI model, not hardware)\n", c[k].name);
		fx_cfg_default(&CFG); CFG.max_ports = 4; world(&CFG); desc_for(64, 0, 5, 6, desc);
		for (p = 1; p <= 3; p++) fx_port_attach(FX_CUR, p, FX_SPEED_HIGH, desc);
		CHECK_EQ(xhci_core_setup(&X), 0); CHECK_EQ(xhci_rings_init(&X, 64, 64), 0); CHECK_EQ(xhci_start(&X), 0); up = 1;
		no_event_db0_n = c[k].no_event; at_ca_db0_n = c[k].at_ca; seen_db0 = 0;
		if (c[k].err == 1) fx_script_cmd(FX_CUR, FX_TRB_CMD_ENABLE_SLOT, FX_CC_NO_SLOTS, 1);
		if (c[k].err == 2) fx_script_cmd(FX_CUR, FX_TRB_CMD_ADDRESS_DEVICE, FX_CC_USB_TRANSACTION, 1);
		{
			uint64_t t0 = fx_now_us(FX_CUR);
			er = xhci_enumerate_ports(&X);
			CHECK_EQ(er, c[k].failed);
			CHECK(fx_now_us(FX_CUR) - t0 < 2u * 1000u * 1000u);              /* a command timeout plus a short abort, no 5 s wait */
		}
		CHECK_EQ(abort_calls, 1);
		for (p = 1; p <= 3; p++) {
			if (p == c[k].bad_port) NOINFO(p - 1);
			else { CHECK_EQ(ax_xhci_dev_info(p - 1, &d), 0); CHECK_EQ(d.vendor, 5); CHECK_EQ(d.port, p); }
		}
		/* the leak line is only for a lost Enable Slot completion; a completed one gives the id and no leak */
		CHECK_EQ(strstr(last_warn, "stays allocated") != NULL, k == 0);
		CHECK_EQ(n_dead_lines, 0);
		clean(); done(); CHECK_EQ(live, 0); CHECK_EQ(bad_free, 0);
	}
}

static void t_abort_fails(void)
{
	uint8_t desc[18]; int p, k;
	static const int rcs[3] = { XHCI_E_TIMEOUT, XHCI_E_DEAD, XHCI_E_BADARG };
	for (k = 0; k < 3; k++) {
		printf("MOCK TEST command abort itself fails with %d: scan stops, controller-level failure (fake xHCI model, not hardware)\n", rcs[k]);
		fx_cfg_default(&CFG); CFG.max_ports = 4; world(&CFG); desc_for(64, 0, 5, 6, desc);
		for (p = 1; p <= 3; p++) fx_port_attach(FX_CUR, p, FX_SPEED_HIGH, desc);
		CHECK_EQ(xhci_core_setup(&X), 0); CHECK_EQ(xhci_rings_init(&X, 64, 64), 0); CHECK_EQ(xhci_start(&X), 0); up = 1;
		no_event_db0_n = 1; seen_db0 = 0; abort_force = 1; abort_force_rc = rcs[k];
		er = xhci_enumerate_ports(&X);
		CHECK_EQ(er, -1);
		CHECK_EQ(abort_calls, 1);
		CHECK(!(fx_peek_portsc(FX_CUR, 2) & FX_PORTSC_PED)); CHECK(!(fx_peek_portsc(FX_CUR, 3) & FX_PORTSC_PED));   /* later ports left alone */
		clean(); done(); CHECK_EQ(live, 0); CHECK_EQ(bad_free, 0);
	}
}

/* P1 and P3 follow W13's review scenarios (agents/L01-W13/T031-W07/w13_port_review.c). */
static uint64_t (*rd_inner)(void *, uint32_t, uint8_t); static uint32_t hide_ccs_until_us;
static uint64_t late_read(void *ctx, uint32_t off, uint8_t w)
{
	uint64_t v = rd_inner(ctx, off, w);
	if (hide_ccs_until_us && off >= X.op_off + 0x400 && off < X.op_off + 0x400 + 0x10u * 8 && ((off - X.op_off - 0x400) % 16) == 0 &&
	    fx_now_us(FX_CUR) < hide_ccs_until_us)
		v &= ~(uint64_t)(0x1u | 0x2u | (0xFu << 10));      /* no connection yet: CCS, PED and speed read 0 */
	return v;
}

static void t_dma32_and_late_ccs(void)
{
	uint8_t desc[18]; struct ax_usb_devinfo d; int k;
	for (k = 0; k < 2; k++) {
		printf("MOCK TEST AC64=%d: every DMA block of the port code %s AX_DMA_32BIT (fake xHCI model, not hardware)\n", k, k ? "needs no" : "carries");
		fx_cfg_default(&CFG); CFG.ac64 = k; world(&CFG); desc_for(64, 0, 1, 2, desc); fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc);
		nflag_calls = noflag_calls = 0;
		CHECK_EQ(bring(), 0); CHECK_EQ(ax_xhci_dev_info(0, &d), 0);
		CHECK(nflag_calls > 0);
		if (!k) CHECK_EQ(noflag_calls, 0);   /* AC64=0: the core, the rings and every context block must be below 4 GiB */
		clean(); done(); CHECK_EQ(live, 0);
	}
	{
		int late[3] = { 80000, 150000, 0 };
		for (k = 0; k < 3; k++) {
			printf("MOCK TEST device shows CCS %d ms after controller start (fake xHCI model, not hardware)\n", late[k] / 1000);
			fx_cfg_default(&CFG); world(&CFG); desc_for(64, 0, 5, 6, desc); fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc);
			rd_inner = HW.read; HW.read = late_read; hide_ccs_until_us = late[k];
			CHECK_EQ(bring(), 0);
			if (late[k] < 100000) CHECK_EQ(ax_xhci_dev_info(0, &d), 0);   /* within the settle time: found */
			else if (late[k] > 100000) NOINFO(0);                          /* slower than the settle time: documented limit */
			hide_ccs_until_us = 0; clean(); done(); CHECK_EQ(live, 0);
		}
	}
}

static void t_dcbaa_order(void)
{
	uint8_t desc[18];
	printf("MOCK TEST DCBAA[slot] is cleared only after Disable Slot has been sent (fake xHCI model, not hardware)\n");
	fx_cfg_default(&CFG); world(&CFG); desc_for(64, 0, 1, 2, desc); fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc);
	CHECK_EQ(xhci_core_setup(&X), 0); CHECK_EQ(xhci_rings_init(&X, 64, 64), 0); CHECK_EQ(xhci_start(&X), 0); up = 1;
	fx_script_cmd(FX_CUR, FX_TRB_CMD_ADDRESS_DEVICE, FX_CC_USB_TRANSACTION, 1);
	dcbaa1_at_db0 = 0;
	er = xhci_enumerate_ports(&X); CHECK_EQ(er, 1);
	CHECK(dcbaa1_at_db0 != 0);                    /* the last doorbell 0 was Disable Slot: the entry was still set then */
	CHECK_EQ((uint64_t)X.dcbaa[1], 0);            /* and it is cleared afterwards */
	clean(); done(); CHECK_EQ(live, 0);
}

static void t_count(void)
{
	uint8_t desc[18]; int k;
	for (k = 0; k < 4; k++) {
		static const char *nm[4] = { "nothing attached", "two good devices", "one good, one stuck reset, one empty", "two stuck, one good" };
		static const int want[4] = { 0, 0, 1, 2 };
		printf("MOCK TEST enumerate_ports count: %s (fake xHCI model, not hardware)\n", nm[k]);
		fx_cfg_default(&CFG); CFG.max_ports = 4; world(&CFG); desc_for(64, 0, 5, 6, desc);
		if (k == 1) { fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc); fx_port_attach(FX_CUR, 3, FX_SPEED_HIGH, desc); }
		if (k == 2) { fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc); fx_port_attach(FX_CUR, 2, FX_SPEED_HIGH, desc); fx_port_set_reset(FX_CUR, 2, FX_PR_NEVER, 50000); }
		if (k == 3) { fx_port_attach(FX_CUR, 1, FX_SPEED_HIGH, desc); fx_port_set_reset(FX_CUR, 1, FX_PR_FAIL, 0);
			      fx_port_attach(FX_CUR, 2, FX_SPEED_HIGH, desc); fx_port_set_reset(FX_CUR, 2, FX_PR_NEVER, 50000);
			      fx_port_attach(FX_CUR, 4, FX_SPEED_HIGH, desc); }
		CHECK_EQ(xhci_core_setup(&X), 0); CHECK_EQ(xhci_rings_init(&X, 64, 64), 0); CHECK_EQ(xhci_start(&X), 0); up = 1;
		er = xhci_enumerate_ports(&X);
		CHECK_EQ(er, want[k]);
		clean(); done(); CHECK_EQ(live, 0); CHECK_EQ(bad_free, 0);
	}
}

static void t_multi(void)
{
	struct ax_usb_devinfo d; uint8_t desc[18];
	SUITE("multiple ports, mixed outcomes"); fx_cfg_default(&CFG); CFG.max_ports = 8; world(&CFG);
	desc_for(64, 0, 0x0001, 0x0001, desc); fx_port_attach(FX_CUR, 2, FX_SPEED_HIGH, desc);
	fx_port_attach(FX_CUR, 3, FX_SPEED_HIGH, desc); fx_port_set_reset(FX_CUR, 3, FX_PR_NEVER, 50000);
	desc_for(8, 0, 0x0002, 0x0002, desc); fx_port_attach(FX_CUR, 5, FX_SPEED_LOW, desc);
	desc_for(9, 0, 0x0003, 0x0003, desc); fx_port_attach(FX_CUR, 8, FX_SPEED_SUPER, desc);
	CHECK_EQ(bring(), 0); CHECK_EQ(ax_xhci_port_count(), 8);
	CHECK_EQ(n_warn, 1);                                              /* exactly one line, for the stuck port */
	NOINFO(0); NOINFO(2); NOINFO(3); NOINFO(5); NOINFO(6);
	CHECK_EQ(ax_xhci_dev_info(1, &d), 0); CHECK_EQ(d.vendor, 1);
	CHECK_EQ(ax_xhci_dev_info(4, &d), 0); CHECK_EQ(d.vendor, 2);
	CHECK_EQ(ax_xhci_dev_info(7, &d), 0); CHECK_EQ(d.vendor, 3); CHECK_EQ(d.port, 8);
	CHECK_EQ(fx_addr_count(FX_CUR), 3);
	clean(); done(); CHECK_EQ(live, 0); CHECK_EQ(bad_free, 0);
}

int main(void)
{
	printf("MOCK TEST xhci_port on the real core and ring code over W08's fakexhci\n");
	arena = mmap(NULL, ARENA, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
	CHECK(arena != MAP_FAILED);
	t_no_device(); t_good(0); t_good(1); t_reset(); t_reset_timing_and_speed(); t_cmd_fail(); t_bad_slot_id(); t_short_and_stall(); t_xfer_faults(); t_hse();
	t_mps_update(); t_dma32_and_late_ccs(); t_dcbaa_order(); t_count(); t_abort(); t_abort_races(); t_abort_fails(); t_multi();
	return FBT_END();
}
