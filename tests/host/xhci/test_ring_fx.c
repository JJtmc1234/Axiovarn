/* SPDX-License-Identifier: MIT */
/* MOCK: xhci_ring.c driven against W08's shared fake xHCI controller (fakexhci.c). Not hardware. Owner: L01-W06.
 * AXSRC: kernel/drivers/usb/xhci_ring.c tests/host/xhci/ring_mem.c */
#include <string.h>
#include <ax/dma.h>
#include "fakexhci.h"
#include "fbtest.h"
#include "ring_mem.h"
#include "../../../kernel/drivers/usb/xhci_core.h"
#include "../../../kernel/drivers/usb/xhci_ring.h"

static struct fakexhci *g_fx; static unsigned g_db0, g_trigger;
static struct ax_xhci_hw g_orig;
/* register-interface wrapper: the Nth write to doorbell 0 makes the model fail with a host system error right after it */
static void hw_write_trig(void *ctx, uint32_t off, uint8_t width, uint64_t val)
{
	g_orig.write(g_orig.ctx, off, width, val);
	if (off == 0x1000 && ++g_db0 == g_trigger && g_trigger) fx_fault(g_fx, FX_F_HSE, 0, 0);
}

struct E { struct fakexhci *fx; struct ax_xhci_hw hw; struct ax_xhci x; struct xhci_rings *r; u64 *dcbaa; };

#define RD(e, o) ((uint32_t)(e)->hw.read((e)->hw.ctx, (o), 4))
#define WR(e, o, v) (e)->hw.write((e)->hw.ctx, (o), 4, (v))

static int env_up(struct E *e, const struct fx_cfg *cfg, u32 cmd_n, u32 ev_n)
{
	rfmem_reset();
	memset(e, 0, sizeof *e);
	e->fx = fx_new(cfg);
	fx_set_phys_map(e->fx, fx_phys_identity, NULL);
	e->hw = fx_hw(e->fx);
	struct ax_xhci *x = &e->x;
	x->hw = &e->hw;
	x->op_off = e->hw.read(e->hw.ctx, 0, 1);
	x->db_off = RD(e, 0x14); x->rt_off = RD(e, 0x18);
	x->max_slots = RD(e, 4) & 0xFF; x->max_slots_en = x->max_slots; x->max_ports = (RD(e, 4) >> 24) & 0xFF;
	x->ac64 = RD(e, 0x10) & 1; x->mmio_len = 0x10000;
	WR(e, x->op_off + FX_USBCMD, FX_CMD_HCRST);                 /* reset like W05's core does, then the rest */
	for (int i = 0; i < 1000 && (RD(e, x->op_off + FX_USBCMD) & FX_CMD_HCRST); i++) e->hw.delay_us(e->hw.ctx, 10);
	for (int i = 0; i < 1000 && (RD(e, x->op_off + FX_USBSTS) & FX_STS_CNR); i++) e->hw.delay_us(e->hw.ctx, 10);
	uint64_t ph = 0;
	e->dcbaa = (u64 *)ax_dma_alloc_flags(2048, 64, 0, &ph);
	WR(e, x->op_off + FX_CONFIG, x->max_slots_en);
	xhci_wr64(x, x->op_off + FX_DCBAAP, ph);
	int rc = xhci_rings_init(x, cmd_n, ev_n);
	e->r = XHCI_RINGS(x);
	if (rc) return rc;
	WR(e, x->op_off + FX_USBCMD, FX_CMD_RS);
	for (int i = 0; i < 1000 && (RD(e, x->op_off + FX_USBSTS) & FX_STS_HCH); i++) e->hw.delay_us(e->hw.ctx, 10);
	return 0;
}
static void env_down(struct E *e)
{
	WR(e, e->x.op_off + FX_USBCMD, 0);
	xhci_rings_free(&e->x);
	ax_dma_free(e->dcbaa, 2048);
	fx_free(e->fx);
	CHECK_EQ(rfmem.live, 0);
}
static int noop(struct E *e, struct xhci_trb *c)
{
	struct xhci_trb in = {0, 0, 0, XHCI_TRB_MK(XHCI_CMD_NOOP, 0)};
	return xhci_cmd(&e->x, &in, c);
}
static void clean(struct E *e, const char *what)
{
	const struct fx_stats *s = fx_get_stats(e->fx);
	if (s->violations || s->bad_width || s->bad_offset) {
		printf("  fake reports for %s: violations %llu bad_width %llu bad_offset %llu\n", what,
		       (unsigned long long)s->violations, (unsigned long long)s->bad_width, (unsigned long long)s->bad_offset);
		for (unsigned i = 0; i < 4 && fx_violation(e->fx, i); i++) printf("    %s\n", fx_violation(e->fx, i));
	}
	CHECK_EQ(s->violations, 0);
	CHECK_EQ(s->bad_width, 0);
	CHECK_EQ(s->bad_offset, 0);
}

int main(void)
{
	FBT_BEGIN("xhci_ring against fakexhci");
	struct fx_cfg cfg; fx_cfg_default(&cfg);
	struct E e; struct xhci_trb c;

	/* wrap of both rings against the shared model: it follows Link TRBs and checks cycle bits itself */
	CHECK_EQ(env_up(&e, &cfg, 16, 16), 0);
	for (int i = 0; i < 60; i++) CHECK_EQ(noop(&e, &c), 0);
	CHECK_EQ(fx_get_stats(e.fx)->cmds_done, 60);
	CHECK_EQ(fx_get_stats(e.fx)->doorbell_cmd, 60);
	CHECK_EQ(e.r->n_events, 60);
	CHECK_EQ(e.r->ev_ccs, fx_event_ring_cycle(e.fx));
	CHECK_EQ(e.r->ev_deq, fx_event_ring_enqueue_index(e.fx));
	CHECK_EQ(fx_get_stats(e.fx)->events_dropped_full, 0);
	clean(&e, "wrap");
	env_down(&e);

	/* forced completion codes and Enable Slot slot ids */
	CHECK_EQ(env_up(&e, &cfg, 16, 16), 0);
	fx_script_cmd(e.fx, XHCI_CMD_NOOP, FX_CC_PARAMETER, 1);
	CHECK_EQ(noop(&e, &c), XHCI_E_CC);
	CHECK_EQ(XHCI_TRB_CC(c.status), FX_CC_PARAMETER);
	CHECK_EQ(noop(&e, &c), 0);
	struct xhci_trb en = {0, 0, 0, XHCI_TRB_MK(XHCI_CMD_ENABLE_SLOT, 0)};
	CHECK_EQ(xhci_cmd(&e.x, &en, &c), 0);
	CHECK(XHCI_TRB_SLOT(c.control) >= 1 && XHCI_TRB_SLOT(c.control) <= e.x.max_slots_en);
	fx_script_cmd(e.fx, XHCI_CMD_ENABLE_SLOT, FX_CC_NO_SLOTS, 1);
	CHECK_EQ(xhci_cmd(&e.x, &en, &c), XHCI_E_NOSLOTS);
	fx_script_slot_id(e.fx, 200);                                  /* beyond MaxSlots: the driver must not trust it */
	CHECK_EQ(xhci_cmd(&e.x, &en, &c), XHCI_E_PROTO);
	clean(&e, "codes");
	env_down(&e);

	/* swallowed completion: bounded timeout, then BUSY, driver never submits a second command */
	CHECK_EQ(env_up(&e, &cfg, 16, 16), 0);
	e.r->cmd_timeout_us = 2000;
	uint64_t t0 = fx_now_us(e.fx);
	fx_fault(e.fx, FX_F_NO_CMD_EVENT, 0, 1);
	CHECK_EQ(noop(&e, &c), XHCI_E_TIMEOUT);
	CHECK(fx_now_us(e.fx) - t0 >= 2000);
	CHECK(fx_now_us(e.fx) - t0 < 20000);                           /* and not much longer: the wait is bounded */
	CHECK_EQ(noop(&e, &c), XHCI_E_BUSY);
	CHECK_EQ(fx_get_stats(e.fx)->doorbell_cmd, 1);
	clean(&e, "timeout");
	env_down(&e);

	/* event written with the wrong cycle bit: the driver must not consume it */
	CHECK_EQ(env_up(&e, &cfg, 16, 16), 0);
	e.r->cmd_timeout_us = 1000;
	fx_fault(e.fx, FX_F_BAD_CYCLE, 0, 1);
	CHECK_EQ(noop(&e, &c), XHCI_E_TIMEOUT);
	CHECK_EQ(e.r->n_events, 0);
	CHECK_EQ(e.r->ev_deq, 0);
	clean(&e, "bad cycle");
	env_down(&e);

	/* duplicated event: the copy is a stale completion, counted, and does not confuse the next command */
	CHECK_EQ(env_up(&e, &cfg, 16, 16), 0);
	fx_fault(e.fx, FX_F_DUP_EVENT, 0, 1);
	CHECK_EQ(noop(&e, &c), 0);
	CHECK_EQ(noop(&e, &c), 0);
	CHECK_EQ(e.r->n_stale_cmd, 1);
	CHECK_EQ(e.r->n_events, 3);
	clean(&e, "dup");
	env_down(&e);

	/* completion with a pointer to a TRB we never submitted */
	CHECK_EQ(env_up(&e, &cfg, 16, 16), 0);
	e.r->cmd_timeout_us = 1000;
	fx_fault(e.fx, FX_F_EVENT_PTR, 0x1230, 1);
	CHECK_EQ(noop(&e, &c), XHCI_E_TIMEOUT);
	CHECK_EQ(e.r->n_bad_ptr, 1);
	clean(&e, "bad ptr");
	env_down(&e);

	/* other events while a command runs: nothing is lost */
	CHECK_EQ(env_up(&e, &cfg, 16, 64), 0);
	uint32_t psc[4] = { 3u << 24, 0, 0x01000000u, XHCI_TRB_MK(XHCI_EV_PORT_STATUS, 0) };
	uint32_t xfer[4] = { 0x1000, 0, 0x01000000u, XHCI_TRB_MK(XHCI_EV_TRANSFER, 0) | (2u << 24) | (3u << 16) };
	CHECK_EQ(fx_inject_event_valid(e.fx, psc), 0);
	CHECK_EQ(fx_inject_event_valid(e.fx, xfer), 0);
	CHECK_EQ(noop(&e, &c), 0);
	u8 ports[4]; CHECK_EQ(xhci_port_events_take(&e.x, ports, 4), 1); CHECK_EQ(ports[0], 3);
	struct xhci_xfer_result xr;
	CHECK_EQ(xhci_xfer_wait(&e.x, 2, 3, &xr, 1), 0);
	CHECK_EQ(xr.trb_phys, 0x1000);
	clean(&e, "other events");
	env_down(&e);

	/* HSE at the 4th doorbell: that command returns DEAD fast, later calls ring nothing, and the model sees no violation */
	CHECK_EQ(env_up(&e, &cfg, 16, 16), 0);
	g_fx = e.fx; g_orig = e.hw; g_db0 = 0; g_trigger = 4;
	e.hw.write = hw_write_trig; e.hw.ctx = e.fx; g_orig.ctx = e.fx;
	for (int i = 0; i < 3; i++) CHECK_EQ(noop(&e, &c), 0);
	fx_fault(e.fx, FX_F_NO_CMD_EVENT, 0, 1);                       /* the dying controller never answers the 4th */
	t0 = fx_now_us(e.fx);
	CHECK_EQ(noop(&e, &c), XHCI_E_DEAD);
	CHECK(fx_now_us(e.fx) - t0 < 1000);                            /* not the 5 s command timeout */
	uint64_t rung = fx_get_stats(e.fx)->doorbell_cmd;
	CHECK_EQ(rung, 4);
	CHECK_EQ(noop(&e, &c), XHCI_E_DEAD);
	CHECK_EQ(xhci_xfer_wait(&e.x, 1, 1, &xr, 5000), XHCI_E_DEAD);
	CHECK_EQ(fx_get_stats(e.fx)->doorbell_cmd, rung);              /* no doorbell after the death */
	CHECK(RD(&e, e.x.op_off + FX_USBSTS) & FX_STS_HSE);
	clean(&e, "HSE");
	g_trigger = 0;
	env_down(&e);

	/* Command abort on W08's model (CRCR.CA: cc 25 then cc 24; the fake rejects CRCR writes while CRR=1 that carry
	 * neither CA nor CS, and masks the pointer to 64 bytes). A stuck command at every position of a 16 TRB ring. */
	for (int k = 0; k < 20; k++) {
		CHECK_EQ(env_up(&e, &cfg, 16, 16), 0);
		for (int i = 0; i < k; i++) CHECK_EQ(noop(&e, &c), 0);
		fx_fault(e.fx, FX_F_CMD_STUCK, 0, 1);
		CHECK_EQ(noop(&e, &c), XHCI_E_TIMEOUT);
		CHECK_EQ(noop(&e, &c), XHCI_E_BUSY);
		CHECK(RD(&e, e.x.op_off + FX_CRCR) & FX_CRCR_CRR);
		t0 = fx_now_us(e.fx);
		CHECK_EQ(xhci_cmd_abort(&e.x), 0);
		CHECK(fx_now_us(e.fx) - t0 < 100000);
		CHECK_EQ(fx_get_stats(e.fx)->cmd_aborts, 1);
		CHECK_EQ(fx_get_stats(e.fx)->ca_idle, 0);
		CHECK_EQ(RD(&e, e.x.op_off + FX_CRCR) & FX_CRCR_CRR, 0);
		for (int i = 0; i < 20; i++) CHECK_EQ(noop(&e, &c), 0);   /* wraps the ring; every command completes */
		clean(&e, "abort");
		env_down(&e);
	}
	/* abort with the completion lost but the command executed: CA hits an idle ring, ignored, no cc 24: bounded TIMEOUT */
	CHECK_EQ(env_up(&e, &cfg, 16, 16), 0);
	fx_fault(e.fx, FX_F_NO_CMD_EVENT, 0, 1);
	CHECK_EQ(noop(&e, &c), XHCI_E_TIMEOUT);
	t0 = fx_now_us(e.fx);
	CHECK_EQ(xhci_cmd_abort(&e.x), 0);                             /* idle ring: nothing to abort, ring restarted */
	CHECK(fx_now_us(e.fx) - t0 <= 100000);                         /* short grace, not 5 s */
	CHECK_EQ(fx_get_stats(e.fx)->ca_idle, 1);
	CHECK_EQ(fx_get_stats(e.fx)->cmd_aborts, 0);
	CHECK_EQ(noop(&e, &c), 0);
	clean(&e, "idle CA");
	env_down(&e);

	/* the command completes at the moment CA lands (W08's FX_F_CMD_EVENT_AT_CA): the completion, with its slot id,
	 * reaches the caller; the ring works afterwards, and at every ring position */
	for (int k = 0; k < 20; k++) {
		CHECK_EQ(env_up(&e, &cfg, 16, 16), 0);
		for (int i = 0; i < k; i++) CHECK_EQ(noop(&e, &c), 0);
		struct xhci_trb en = {0, 0, 0, XHCI_TRB_MK(XHCI_CMD_ENABLE_SLOT, 0)};
		fx_fault(e.fx, FX_F_CMD_EVENT_AT_CA, 0, 1);
		CHECK_EQ(xhci_cmd(&e.x, &en, &c), XHCI_E_TIMEOUT);
		CHECK(fx_slot_enabled(e.fx, 1));                           /* the controller did allocate the slot */
		CHECK_EQ(xhci_cmd_abort(&e.x), XHCI_ABORT_COMPLETED);
		struct xhci_cmd_result lr;
		CHECK_EQ(xhci_cmd_late_result(&e.x, &lr), 0);
		CHECK_EQ(lr.cc, 1); CHECK_EQ(lr.slot_id, 1);               /* the slot id is not lost */
		for (int i = 0; i < 20; i++) CHECK_EQ(noop(&e, &c), 0);
		clean(&e, "completion at CA");
		env_down(&e);
	}

	return FBT_END();
}
