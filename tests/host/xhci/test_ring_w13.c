/* SPDX-License-Identifier: MIT */
/* MOCK review tests for xhci_ring.c (L01-W13) against W08's fakexhci. Software model, not hardware.
 * Exit 0 = all pass, 1 = a check failed. Needs xhci_core.h from W05, fakexhci from W08, ring_mem.c from W06.
 * AXSRC: kernel/drivers/usb/xhci_ring.c tests/host/xhci/ring_mem.c */
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <ax/dma.h>
#include "fakexhci.h"
#include "fbtest.h"
#include "ring_mem.h"
#include "../../../kernel/drivers/usb/xhci_core.h"
#include "../../../kernel/drivers/usb/xhci_ring.h"

static uint64_t bus_add;
static struct fakexhci *g_fx; static struct ax_xhci_hw g_inner; static int die_after_db0, log_count;
static void kill_write(void *c, uint32_t off, uint8_t w, uint64_t v)
{
	g_inner.write(g_inner.ctx, off, w, v);
	if (die_after_db0 && off == 0x1000 && v == 0) { die_after_db0 = 0; fx_fault(g_fx, FX_F_HSE, 0, 1); }   /* DB0 rung: completion is posted, then the controller dies */
	(void)c;
}

uint64_t ax_phys_to_bus(uint64_t p) { return p + bus_add; }
/* bus address -> host pointer; refuses anything that is not a mapped page (a driver that forgets ax_phys_to_bus
 * hands the fake a plain phys address, which this must reject instead of dereferencing) */
static void *bus_map(void *ctx, uint64_t a, size_t len)
{
	unsigned char vec[2]; uintptr_t p, pg = (uintptr_t)sysconf(_SC_PAGESIZE);
	(void)ctx;
	if (a < bus_add || !a || a - bus_add < 0x10000) return NULL;
	p = (uintptr_t)(a - bus_add);
	if (mincore((void *)(p & ~(pg - 1)), pg, vec) != 0) return NULL;
	if (len > 1 && mincore((void *)((p + len - 1) & ~(pg - 1)), pg, vec) != 0) return NULL;
	return (void *)p;
}

struct E { struct fakexhci *fx; struct ax_xhci_hw hw; struct ax_xhci x; struct xhci_rings *r; u64 *dcbaa; };
#define RD(e, o) ((uint32_t)(e)->hw.read((e)->hw.ctx, (o), 4))
#define WR(e, o, v) (e)->hw.write((e)->hw.ctx, (o), 4, (v))

static int env_up(struct E *e, const struct fx_cfg *cfg, u32 cmd_n, u32 ev_n)
{
	rfmem_reset();
	memset(e, 0, sizeof *e);
	e->fx = fx_new(cfg);
	if (bus_add) fx_set_phys_map(e->fx, bus_map, NULL); else fx_set_phys_map(e->fx, fx_phys_identity, NULL);
	e->hw = fx_hw(e->fx);
	struct ax_xhci *x = &e->x;
	x->hw = &e->hw;
	x->op_off = e->hw.read(e->hw.ctx, 0, 1);
	x->db_off = RD(e, 0x14); x->rt_off = RD(e, 0x18);
	x->max_slots = RD(e, 4) & 0xFF; x->max_slots_en = x->max_slots;
	x->max_ports = (RD(e, 4) >> 24) & 0xFF;
	x->ac64 = RD(e, 0x10) & 1; x->mmio_len = 0x10000;
	WR(e, x->op_off + FX_USBCMD, FX_CMD_HCRST);
	for (int i = 0; i < 1000 && (RD(e, x->op_off + FX_USBCMD) & FX_CMD_HCRST); i++) e->hw.delay_us(e->hw.ctx, 10);
	for (int i = 0; i < 1000 && (RD(e, x->op_off + FX_USBSTS) & FX_STS_CNR); i++) e->hw.delay_us(e->hw.ctx, 10);
	uint64_t ph = 0;
	e->dcbaa = (u64 *)ax_dma_alloc_flags(2048, 64, 0, &ph);
	WR(e, x->op_off + FX_CONFIG, x->max_slots_en);
	xhci_wr64(x, x->op_off + FX_DCBAAP, ph + bus_add);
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
}
static int noop(struct E *e, struct xhci_trb *c)
{
	struct xhci_trb in = {0, 0, 0, XHCI_TRB_MK(XHCI_CMD_NOOP, 0)};
	return xhci_cmd(&e->x, &in, c);
}

int main(void)
{
	FBT_BEGIN("xhci_ring review (W13)");
	struct fx_cfg cfg; fx_cfg_default(&cfg);
	struct E e; struct xhci_trb c; int i;

	/* K1 stress: both rings at the smallest and largest size, many laps, fake reports no violation */
	{ static const u32 sz[2] = { 16, 256 };
	  for (int k = 0; k < 2; k++) {
		CHECK_EQ(env_up(&e, &cfg, sz[k], sz[k]), 0);
		for (i = 0; i < 700; i++) { int rc = noop(&e, &c); if (rc) { CHECK_EQ(rc, 0); break; } }
		CHECK_EQ(fx_get_stats(e.fx)->violations, 0); CHECK_EQ(fx_get_stats(e.fx)->events_dropped_full, 0);
		CHECK_EQ(e.r->ev_ccs, fx_event_ring_cycle(e.fx)); CHECK_EQ(e.r->ev_deq, fx_event_ring_enqueue_index(e.fx));
		env_down(&e); CHECK_EQ(rfmem.live, 0); } }

	/* K2 duplicate completion event: later commands still work, stale count rises, no violation */
	CHECK_EQ(env_up(&e, &cfg, 16, 16), 0);
	fx_fault(e.fx, FX_F_DUP_EVENT, 0, 1);
	for (i = 0; i < 6; i++) CHECK_EQ(noop(&e, &c), 0);
	CHECK(e.r->n_stale_cmd >= 1); CHECK_EQ(fx_get_stats(e.fx)->violations, 0);
	env_down(&e);

	/* K3 event ring burst: more events than fit are posted over time; nothing lost, ERDP keeps up */
	CHECK_EQ(env_up(&e, &cfg, 16, 16), 0);
	{ uint32_t t[4] = { 0, 0, 1u << 24, (34u << 10) };      /* port status change events for ports 1..4 */
	  int posted = 0;
	  for (int round = 0; round < 10; round++) {
		for (int p = 1; p <= 4; p++) { t[0] = (uint32_t)p << 24; if (fx_inject_event_valid(e.fx, t) == 0) posted++; }
		xhci_events_drain(&e.x);
	  }
	  CHECK_EQ(posted, 40); CHECK_EQ(e.r->n_events, 40);
	  u8 ports[8]; CHECK_EQ(xhci_port_events_take(&e.x, ports, 8), 4); }
	env_down(&e);

	/* D1 gate review: a completion posted before the controller dies is returned, not lost */
	CHECK_EQ(env_up(&e, &cfg, 16, 16), 0);
	g_fx = e.fx; g_inner = e.hw; e.hw.write = kill_write; die_after_db0 = 1;
	CHECK_EQ(noop(&e, &c), 0);
	CHECK_EQ(noop(&e, &c), XHCI_E_DEAD);                 /* now dead: refused, nothing enqueued */
	CHECK_EQ(fx_get_stats(e.fx)->doorbell_cmd, 1);        /* the second doorbell was never rung */
	CHECK_EQ(fx_get_stats(e.fx)->violations, 0);
	/* D2 re-arm: restart (clear HSE, toggle RS) and command works again; a second death logs a new line */
	{ struct ax_xhci *x = &e.x; unsigned l0 = rf_printk_lines_get();
	  CHECK_EQ(noop(&e, &c), XHCI_E_DEAD); CHECK_EQ(rf_printk_lines_get(), l0);       /* one line per episode */
	  e.hw.write = g_inner.write; WR(&e, x->op_off + FX_USBSTS, XHCI_STS_HSE);
	  WR(&e, x->op_off + FX_USBCMD, 0); WR(&e, x->op_off + FX_USBCMD, FX_CMD_RS);
	  CHECK_EQ(noop(&e, &c), 0);                                                         /* alive: re-arms */
	  fx_fault(e.fx, FX_F_HSE, 0, 1);
	  l0 = rf_printk_lines_get(); CHECK_EQ(noop(&e, &c), XHCI_E_DEAD); CHECK_EQ(rf_printk_lines_get(), l0 + 1); }
	env_down(&e);

	/* R1 (finding): a swallowed completion wedges the command ring and EVERY later command burns a full timeout.
	 * A caller that enumerates N ports then waits N * 5 s. Expect a later command to fail fast. */
	CHECK_EQ(env_up(&e, &cfg, 16, 16), 0);
	fx_fault(e.fx, FX_F_NO_CMD_EVENT, 0, 1);
	CHECK_EQ(noop(&e, &c), XHCI_E_TIMEOUT);
	for (i = 0; i < 3; i++) {
		uint64_t t0 = fx_now_us(e.fx);
		int rc = noop(&e, &c);
		uint64_t dt = fx_now_us(e.fx) - t0;
		CHECK_EQ(rc, XHCI_E_BUSY);                    /* documented: stays BUSY, no recovery */
		if (dt > 250000) { printf("  R1: later command %d took %llu ms of fake time and returned BUSY\n", i, (unsigned long long)(dt / 1000)); }
		CHECK(dt <= 250000);                          /* should fail fast once the ring is known to be wedged */
	}
	env_down(&e);

	/* R2 (finding): controller halted by a host system error: commands still wait the full timeout */
	CHECK_EQ(env_up(&e, &cfg, 16, 16), 0);
	fx_fault(e.fx, FX_F_HSE, 0, 1);
	{ uint64_t t0 = fx_now_us(e.fx); int rc = noop(&e, &c); uint64_t dt = fx_now_us(e.fx) - t0;
	  CHECK(rc != 0); CHECK(dt <= 250000); }
	env_down(&e);

	/* R3 (finding): ring addresses must be BUS addresses (ax_phys_to_bus), the same as W05 does for DCBAA */
	bus_add = 1ull << 32; cfg.ac64 = 1;
	{ int rc = env_up(&e, &cfg, 16, 16); CHECK_EQ(rc, 0);
	  if (rc == 0) { CHECK_EQ(noop(&e, &c), 0); CHECK_EQ(fx_get_stats(e.fx)->violations, 0);
	                 CHECK_EQ(e.r->cmd_pending_phys, 0); }
	  else CHECK(0);
	  if (rc == 0) env_down(&e); }
	bus_add = 0; fx_cfg_default(&cfg);

	/* R4 (finding): Port Status Change events for a port the controller does not have must not be recorded */
	CHECK_EQ(env_up(&e, &cfg, 16, 16), 0);
	{ uint32_t t[4] = { 200u << 24, 0, 0, (34u << 10) };
	  CHECK_EQ(fx_inject_event_valid(e.fx, t), 0); xhci_events_drain(&e.x);
	  u8 ports[8]; CHECK_EQ(xhci_port_events_take(&e.x, ports, 8), 0); }
	env_down(&e);

	/* R5 (finding): xhci_cmd_submit(timeout_ms = 30000) gives up after 20 s of fake time (iteration cap) */
	CHECK_EQ(env_up(&e, &cfg, 16, 16), 0);
	fx_fault(e.fx, FX_F_NO_CMD_EVENT, 0, 1);
	{ struct xhci_cmd_result res; uint64_t t0 = fx_now_us(e.fx);
	  int rc = xhci_cmd_submit(&e.x, 0, 0, XHCI_TRB_MK(XHCI_CMD_NOOP, 0), &res, 30000);
	  uint64_t dt = fx_now_us(e.fx) - t0; CHECK_EQ(rc, XHCI_E_TIMEOUT);
	  if (dt < 30000000ull) printf("  R5: asked 30000 ms, waited %llu ms\n", (unsigned long long)(dt / 1000));
	  CHECK(dt >= 30000000ull); }
	env_down(&e);

	/* R6 (nit): after xhci_rings_free the halted controller still holds CRCR/ERSTBA/ERDP of freed memory */
	CHECK_EQ(env_up(&e, &cfg, 16, 16), 0);
	{ struct ax_xhci x = e.x; WR(&e, x.op_off + FX_USBCMD, 0); xhci_rings_free(&e.x);
	  CHECK_EQ(RD(&e, x.rt_off + FX_ERSTBA(0)), 0); CHECK_EQ(RD(&e, x.rt_off + FX_ERSTBA(0) + 4), 0);
	  ax_dma_free(e.dcbaa, 2048); fx_free(e.fx); }

	/* K4 64 KiB rule: a block that crosses a 64 KiB line is refused and nothing leaks */
	CHECK_EQ(env_up(&e, &cfg, 16, 16), 0); env_down(&e);
	rfmem_reset(); rfmem.force_cross = 1;
	{ struct E f; memset(&f, 0, sizeof f); f.fx = fx_new(&cfg); fx_set_phys_map(f.fx, fx_phys_identity, NULL); f.hw = fx_hw(f.fx);
	  f.x.hw = &f.hw; f.x.op_off = 0x20; f.x.rt_off = RD(&f, 0x18); f.x.db_off = RD(&f, 0x14); f.x.max_slots = f.x.max_slots_en = 8; f.x.ac64 = true;
	  CHECK(xhci_rings_init(&f.x, 16, 16) != 0); CHECK_EQ(rfmem.live, 0); CHECK(f.x.rings == NULL); fx_free(f.fx); }
	return FBT_END();
}
