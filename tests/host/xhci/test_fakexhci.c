/* SPDX-License-Identifier: MIT */
/* MOCK self-test of the fake xHCI model, driven by a small reference "driver" written here from the xHCI spec
 * (not from W05/W06/W07 code). Nothing here touches hardware. Memory is host memory with phys == virt. */
#include "fakexhci.h"
#include "fbtest.h"
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static struct ax_xhci_hw H;
static struct fakexhci *FX;
static uint32_t OP, RT, DB;

#define RD(o) ((uint32_t)H.read(H.ctx, (o), 4))
#define WR(o, v) H.write(H.ctx, (o), 4, (v))

static void *allocs[256]; static int nallocs;
static void dma_free_all(void) { while (nallocs) free(allocs[--nallocs]); }
static void done(void) { fx_free(FX); FX = NULL; dma_free_all(); }
static void *dma(size_t n, uint64_t *phys)
{
	void *p = NULL;
	if (posix_memalign(&p, 4096, n) || nallocs >= 256) abort();
	allocs[nallocs++] = p;
	memset(p, 0, n);
	*phys = (uint64_t)(uintptr_t)p;
	return p;
}
static void wr64(uint32_t off, uint64_t v) { WR(off, (uint32_t)v); WR(off + 4, (uint32_t)(v >> 32)); }

struct env {
	uint64_t *dcbaa; uint64_t dcbaa_p;
	uint32_t *cmd; uint64_t cmd_p; int cmd_enq, cmd_cyc;
	uint32_t *ev; uint64_t ev_p; int ev_deq, ev_cyc;
	int ctx;           /* context size */
	int slots;
};
#define RING 64

static int wait_clear(uint32_t off, uint32_t mask, int want_set)
{
	for (int i = 0; i < 1000; i++) {
		if (((RD(off) & mask) != 0) == want_set) return 1;
		H.delay_us(H.ctx, 10);
	}
	return 0;
}

static void setup(const struct fx_cfg *cfg, struct env *e)
{
	FX = fx_new(cfg);
	fx_set_phys_map(FX, fx_phys_identity, NULL);
	H = fx_hw(FX);
	OP = H.read(H.ctx, 0, 1);
	RT = RD(0x18); DB = RD(0x14);
	memset(e, 0, sizeof(*e));
	e->ctx = (RD(0x10) & 4) ? 64 : 32;
	e->slots = RD(4) & 0xFF;
}

static void (*g_prerun)(struct env *);
static int bringup(struct env *e)
{
	WR(OP + FX_USBCMD, FX_CMD_HCRST);
	if (!wait_clear(OP + FX_USBCMD, FX_CMD_HCRST, 0)) return -1;
	if (!wait_clear(OP + FX_USBSTS, FX_STS_CNR, 0)) return -2;
	e->dcbaa = dma(2048, &e->dcbaa_p);
	e->cmd = dma(RING * 16, &e->cmd_p);
	e->ev = dma(RING * 16, &e->ev_p);
	uint64_t erst_p; uint64_t *erst = dma(64, &erst_p);
	erst[0] = e->ev_p; erst[1] = RING;
	WR(OP + FX_CONFIG, (uint32_t)e->slots);
	wr64(OP + FX_DCBAAP, e->dcbaa_p);
	wr64(OP + FX_CRCR, e->cmd_p | 1);
	WR(RT + FX_ERSTSZ(0), 1);
	wr64(RT + FX_ERDP(0), e->ev_p);
	wr64(RT + FX_ERSTBA(0), erst_p);
	e->cmd_cyc = 1; e->ev_cyc = 1;
	if (g_prerun) g_prerun(e);
	WR(OP + FX_USBCMD, FX_CMD_RS | FX_CMD_INTE);
	return wait_clear(OP + FX_USBSTS, FX_STS_HCH, 0) ? 0 : -3;
}

static uint64_t cmd_submit(struct env *e, uint32_t d0, uint32_t d1, uint32_t d2, uint32_t type_slot_flags)
{
	uint32_t *t = e->cmd + 4 * e->cmd_enq;
	uint64_t at = e->cmd_p + 16ull * e->cmd_enq;
	t[0] = d0; t[1] = d1; t[2] = d2;
	t[3] = type_slot_flags | (uint32_t)e->cmd_cyc;
	e->cmd_enq++;
	if (e->cmd_enq == RING - 1) {                 /* link TRB in the last slot, toggle cycle */
		uint32_t *l = e->cmd + 4 * (RING - 1);
		l[0] = (uint32_t)e->cmd_p; l[1] = (uint32_t)(e->cmd_p >> 32); l[2] = 0;
		l[3] = (FX_TRB_LINK << 10) | 2u | (uint32_t)e->cmd_cyc;
		e->cmd_enq = 0; e->cmd_cyc = !e->cmd_cyc;
	}
	return at;
}
static void ring_cmd(void) { WR(DB, 0); }

/* returns 1 and fills out[4] if a valid event is available */
static int ev_get(struct env *e, uint32_t out[4])
{
	uint32_t *t = e->ev + 4 * e->ev_deq;
	if ((int)(t[3] & 1) != e->ev_cyc) return 0;
	memcpy(out, t, 16);
	e->ev_deq++;
	if (e->ev_deq == RING) { e->ev_deq = 0; e->ev_cyc = !e->ev_cyc; }
	wr64(RT + FX_ERDP(0), (e->ev_p + 16ull * e->ev_deq) | 8);
	return 1;
}
static int cc_of(const uint32_t ev[4]) { return ev[2] >> 24; }

static int has_viol(const char *sub)
{
	for (unsigned i = 0; fx_violation(FX, i); i++)
		if (strstr(fx_violation(FX, i), sub)) return 1;
	return 0;
}

static void caps_and_reset(void)
{
	struct fx_cfg c; struct env e;
	fx_cfg_default(&c);
	c.max_slots = 12; c.max_ports = 6; c.ctx64 = 1; c.scratchpads = 37; c.erst_max_log2 = 3;
	setup(&c, &e);
	CHECK_EQ(RD(0x00), 0x01000020u);
	CHECK_EQ(RD(0x04), (6u << 24) | (1u << 8) | 12u);
	CHECK_EQ((RD(0x08) >> 21) & 31, 1u);               /* 37 = hi 1, lo 5 */
	CHECK_EQ((RD(0x08) >> 27) & 31, 5u);
	CHECK_EQ((RD(0x08) >> 4) & 15, 3u);
	CHECK_EQ(RD(0x10) & 7, 4u);                        /* CSZ only */
	CHECK_EQ(RD(0x14), 0x1000u);
	CHECK_EQ(RD(0x18), 0x2000u);
	CHECK_EQ(H.read(H.ctx, 2, 2), 0x0100u);
	CHECK_EQ(RD(OP + FX_PAGESIZE), 1u);
	CHECK_EQ(RD(OP + FX_USBSTS) & FX_STS_HCH, 1u);      /* powers up halted */
	WR(OP + FX_USBCMD, FX_CMD_HCRST);
	CHECK_EQ(RD(OP + FX_USBCMD) & FX_CMD_HCRST, FX_CMD_HCRST);
	CHECK_EQ(RD(OP + FX_USBSTS) & FX_STS_CNR, FX_STS_CNR);
	CHECK(wait_clear(OP + FX_USBCMD, FX_CMD_HCRST, 0));
	CHECK(wait_clear(OP + FX_USBSTS, FX_STS_CNR, 0));
	CHECK_EQ(fx_get_stats(FX)->violations, 0u);
	done();

	/* HCRST that never completes, CNR that never clears */
	fx_cfg_default(&c); c.hcrst_us = 0xFFFFFFFFu;
	setup(&c, &e);
	WR(OP + FX_USBCMD, FX_CMD_HCRST);
	CHECK(!wait_clear(OP + FX_USBCMD, FX_CMD_HCRST, 0));
	done();
	fx_cfg_default(&c); c.cnr_us = 0xFFFFFFFFu;
	setup(&c, &e);
	WR(OP + FX_USBCMD, FX_CMD_HCRST);
	CHECK(wait_clear(OP + FX_USBCMD, FX_CMD_HCRST, 0));
	CHECK(!wait_clear(OP + FX_USBSTS, FX_STS_CNR, 0));
	done();

	/* HCRST while running is a violation */
	fx_cfg_default(&c); setup(&c, &e);
	CHECK_EQ(bringup(&e), 0);
	CHECK_EQ(fx_running(FX), 1);
	WR(OP + FX_USBCMD, FX_CMD_HCRST);
	CHECK(fx_get_stats(FX)->violations >= 1);
	done();

	/* HCH stuck: clearing R/S never halts */
	fx_cfg_default(&c); c.hch_stuck = 1; setup(&c, &e);
	CHECK_EQ(bringup(&e), 0);
	WR(OP + FX_USBCMD, 0);
	CHECK(!wait_clear(OP + FX_USBSTS, FX_STS_HCH, 1));
	done();

	/* no 4K pages */
	fx_cfg_default(&c); c.pagesize = 2; setup(&c, &e);
	CHECK_EQ(RD(OP + FX_PAGESIZE), 2u);
	done();
}

static void legacy_handoff(void)
{
	struct fx_cfg c; struct env e;
	fx_cfg_default(&c); c.legacy_handoff = 1; c.bios_release_us = 200;
	setup(&c, &e);
	uint32_t x = (RD(0x10) >> 16) * 4;
	CHECK_EQ(x, 0x3000u);
	uint32_t cap = RD(x);
	CHECK_EQ(cap & 0xFF, 1u);
	CHECK_EQ((cap >> 16) & 1, 1u);                       /* BIOS owned */
	WR(x, cap | (1u << 24));                             /* OS owned */
	CHECK(wait_clear(x, 1u << 16, 0));                   /* BIOS lets go */
	CHECK_EQ((RD(x) >> 24) & 1, 1u);
	done();
	fx_cfg_default(&c); c.legacy_handoff = 1; c.bios_release_us = 0xFFFFFFFFu;
	setup(&c, &e);
	WR(x, RD(x) | (1u << 24));
	CHECK(!wait_clear(x, 1u << 16, 0));                  /* never releases */
	done();
	fx_cfg_default(&c); c.xecp_mode = 2; setup(&c, &e);
	CHECK_EQ(RD(0x10) >> 16, 0xFFFFu);
	done();
	fx_cfg_default(&c); c.xecp_mode = 1; setup(&c, &e);
	CHECK_EQ(RD(0x3000 + 8 * 100) & 0xFFFF, 0x0202u);    /* chain never ends */
	done();
}

static void commands_and_rings(void)
{
	struct fx_cfg c; struct env e; uint32_t ev[4];
	fx_cfg_default(&c); setup(&c, &e);
	CHECK_EQ(bringup(&e), 0);
	/* ring/event wrap: 150 no-ops across a 64-TRB command ring (63 usable + link) and a 64-TRB event ring */
	int ok = 1;
	for (int i = 0; i < 150; i++) {
		uint64_t at = cmd_submit(&e, 0, 0, 0, FX_TRB_CMD_NOOP << 10);
		ring_cmd();
		if (!ev_get(&e, ev) || cc_of(ev) != FX_CC_SUCCESS || ((ev[3] >> 10) & 63) != FX_TRB_EV_CMD_COMPLETION ||
		    ev[0] != (uint32_t)at || ev[1] != (uint32_t)(at >> 32)) { ok = 0; break; }
	}
	CHECK(ok);
	CHECK_EQ(fx_get_stats(FX)->cmds_done, 150u);
	CHECK(e.ev_cyc == 0 || e.ev_cyc == 1);
	CHECK_EQ(fx_event_ring_enqueue_index(FX), 150 % RING);
	CHECK_EQ(fx_event_ring_cycle(FX), (150 / RING) % 2 == 0);
	CHECK_EQ(fx_get_stats(FX)->violations, 0u);
	CHECK((RD(OP + FX_USBSTS) & FX_STS_EINT) != 0);
	WR(OP + FX_USBSTS, FX_STS_EINT);
	CHECK((RD(OP + FX_USBSTS) & FX_STS_EINT) == 0);      /* RW1C */

	/* Enable Slot, then slots run out */
	int got[16], n = 0;
	for (int i = 0; i < 9; i++) {
		cmd_submit(&e, 0, 0, 0, FX_TRB_CMD_ENABLE_SLOT << 10);
		ring_cmd();
		CHECK(ev_get(&e, ev));
		if (i < 8) { CHECK_EQ(cc_of(ev), FX_CC_SUCCESS); got[n++] = ev[3] >> 24; }
		else CHECK_EQ(cc_of(ev), FX_CC_NO_SLOTS);
	}
	CHECK(got[0] == 1 && got[7] == 8);
	/* scripted completion code and no side effect */
	fx_script_cmd(FX, FX_TRB_CMD_DISABLE_SLOT, FX_CC_PARAMETER, 1);
	cmd_submit(&e, 0, 0, 0, (FX_TRB_CMD_DISABLE_SLOT << 10) | (3u << 24));
	ring_cmd(); CHECK(ev_get(&e, ev)); CHECK_EQ(cc_of(ev), FX_CC_PARAMETER);
	CHECK_EQ(fx_slot_enabled(FX, 3), 1);
	cmd_submit(&e, 0, 0, 0, (FX_TRB_CMD_DISABLE_SLOT << 10) | (3u << 24));
	ring_cmd(); CHECK(ev_get(&e, ev)); CHECK_EQ(cc_of(ev), FX_CC_SUCCESS);
	CHECK_EQ(fx_slot_enabled(FX, 3), 0);
	/* faults */
	fx_fault(FX, FX_F_NO_CMD_EVENT, 0, 1);
	cmd_submit(&e, 0, 0, 0, FX_TRB_CMD_NOOP << 10); ring_cmd();
	CHECK(!ev_get(&e, ev));
	fx_fault(FX, FX_F_DUP_EVENT, 0, 1);
	cmd_submit(&e, 0, 0, 0, FX_TRB_CMD_NOOP << 10); ring_cmd();
	CHECK(ev_get(&e, ev)); CHECK(ev_get(&e, ev)); CHECK(!ev_get(&e, ev));
	fx_fault(FX, FX_F_BAD_CYCLE, 0, 1);
	cmd_submit(&e, 0, 0, 0, FX_TRB_CMD_NOOP << 10); ring_cmd();
	CHECK(!ev_get(&e, ev));
	done();

	/* unknown command is a TRB error and a violation; DB0 while halted is a violation */
	fx_cfg_default(&c); setup(&c, &e); CHECK_EQ(bringup(&e), 0);
	cmd_submit(&e, 0, 0, 0, 0x30u << 10); ring_cmd(); CHECK(ev_get(&e, ev)); CHECK_EQ(cc_of(ev), FX_CC_TRB);
	CHECK_EQ(fx_get_stats(FX)->violations, 1u);
	WR(OP + FX_USBCMD, 0);
	CHECK(wait_clear(OP + FX_USBSTS, FX_STS_HCH, 1));
	ring_cmd();
	CHECK_EQ(fx_get_stats(FX)->violations, 2u);
	CHECK(fx_violation(FX, 1) != NULL);
	done();
}

static const uint8_t DESC[18] = { 18, 1, 0x00, 0x02, 9, 0, 1, 64, 0x34, 0x12, 0x78, 0x56, 0x00, 0x01, 1, 2, 3, 1 };

struct xfer { uint32_t *ring; uint64_t ring_p; };

static void enum_device(int ctx64, enum fx_speed sp, int mps, int slot_speed, uint64_t expect_viol, const char *viol_text)
{
	struct fx_cfg c; struct env e; uint32_t ev[4];
	fx_cfg_default(&c); c.ctx64 = ctx64; setup(&c, &e);
	fx_port_attach(FX, 2, sp, DESC);
	CHECK_EQ(bringup(&e), 0);
	uint32_t ps = RD(OP + FX_PORTSC(2));
	CHECK_EQ(ps & FX_PORTSC_CCS, 1u);
	CHECK_EQ((ps >> 10) & 15, (uint32_t)sp);
	CHECK_EQ(ps & FX_PORTSC_PED, 0u);
	/* port reset: write PR only (preserve nothing else), wait, then PED/PRC set. Clear change bits with W1C. */
	WR(OP + FX_PORTSC(2), FX_PORTSC_PR | FX_PORTSC_PP);
	CHECK(wait_clear(OP + FX_PORTSC(2), FX_PORTSC_PR, 0));
	ps = RD(OP + FX_PORTSC(2));
	CHECK_EQ(ps & FX_PORTSC_PED, FX_PORTSC_PED);
	CHECK_EQ(ps & FX_PORTSC_PRC, FX_PORTSC_PRC);
	CHECK_EQ(fx_get_stats(FX)->port_disable_writes, 0u);
	WR(OP + FX_PORTSC(2), FX_PORTSC_PRC | FX_PORTSC_CSC | FX_PORTSC_PP);   /* W1C, PED left 0 */
	ps = RD(OP + FX_PORTSC(2));
	CHECK_EQ(ps & (FX_PORTSC_PRC | FX_PORTSC_CSC), 0u);
	CHECK_EQ(ps & FX_PORTSC_PED, FX_PORTSC_PED);
	/* Enable Slot */
	cmd_submit(&e, 0, 0, 0, FX_TRB_CMD_ENABLE_SLOT << 10); ring_cmd();
	CHECK(ev_get(&e, ev) && cc_of(ev) == FX_CC_SUCCESS);   /* port events came first? consume until cmd completion */
	int slot = 1;
	/* the Port Status Change events posted earlier must be present; drain what is left */
	/* device context + EP0 ring + input context */
	uint64_t dev_p, ring_p, in_p, buf_p;
	uint8_t *devctx = dma(2 * e.ctx, &dev_p);
	uint32_t *ring = dma(16 * 16, &ring_p);
	uint8_t *in = dma(3 * e.ctx, &in_p);
	uint8_t *buf = dma(64, &buf_p);
	e.dcbaa[slot] = dev_p;
	uint32_t *ic = (uint32_t *)in, *sc = (uint32_t *)(in + e.ctx), *ep = (uint32_t *)(in + 2 * e.ctx);
	ic[1] = 3;
	sc[0] = ((uint32_t)slot_speed << 20) | (1u << 27); sc[1] = 2u << 16;
	ep[1] = (3u << 1) | (4u << 3) | ((uint32_t)mps << 16);
	ep[2] = (uint32_t)ring_p | 1; ep[3] = (uint32_t)(ring_p >> 32);
	cmd_submit(&e, (uint32_t)in_p, (uint32_t)(in_p >> 32), 0, (FX_TRB_CMD_ADDRESS_DEVICE << 10) | ((uint32_t)slot << 24));
	ring_cmd();
	int found = 0;
	while (ev_get(&e, ev)) if (((ev[3] >> 10) & 63) == FX_TRB_EV_CMD_COMPLETION) { found = 1; CHECK_EQ(cc_of(ev), FX_CC_SUCCESS); }
	CHECK(found);
	CHECK_EQ(fx_slot_state(FX, slot), 2);
	CHECK_EQ(fx_addr_count(FX), 1u);
	const struct fx_addr_record *r = fx_addr_get(FX, 0);
	CHECK(r != NULL);
	if (r) {
		CHECK_EQ(r->slot_id, slot); CHECK_EQ(r->bsr, 0); CHECK_EQ(r->speed, (unsigned)slot_speed);
		CHECK_EQ(r->root_hub_port, 2u); CHECK_EQ(r->max_packet, (unsigned)mps); CHECK_EQ(r->ep_type, 4u);
		CHECK_EQ(r->tr_dequeue, ring_p); CHECK_EQ(r->dcs, 1); CHECK_EQ(r->add_flags, 3u); CHECK_EQ(r->route_string, 0u);
		CHECK_EQ(r->context_entries, 1u); CHECK_EQ(r->result, FX_CC_SUCCESS);
	}
	uint32_t d3; memcpy(&d3, devctx + 12, 4);
	CHECK_EQ(d3 >> 27, 2u);                                   /* slot state Addressed */
	CHECK_EQ(d3 & 0xFF, (uint32_t)slot);                      /* USB address assigned */
	/* GET_DESCRIPTOR 8 bytes: setup(IDT) + data(IN, IOC) + status(OUT, IOC) */
	ring[0] = 0x01000680u | 0x80u; ring[1] = 8u << 16; ring[2] = 8; ring[3] = (FX_TRB_SETUP << 10) | (1u << 6) | (3u << 16) | 1;
	ring[4] = (uint32_t)buf_p; ring[5] = (uint32_t)(buf_p >> 32); ring[6] = 8; ring[7] = (FX_TRB_DATA << 10) | (1u << 16) | (1u << 5) | 1;
	ring[8] = 0; ring[9] = 0; ring[10] = 0; ring[11] = (FX_TRB_STATUS << 10) | (1u << 5) | 1;
	WR(DB + 4 * slot, 1);
	CHECK(ev_get(&e, ev)); CHECK_EQ((ev[3] >> 10) & 63, (uint32_t)FX_TRB_EV_TRANSFER);
	CHECK_EQ(cc_of(ev), FX_CC_SUCCESS); CHECK_EQ(ev[2] & 0xFFFFFF, 0u);
	CHECK_EQ((ev[3] >> 24), (uint32_t)slot); CHECK_EQ((ev[3] >> 16) & 31, 1u);
	CHECK(ev_get(&e, ev)); CHECK_EQ(cc_of(ev), FX_CC_SUCCESS);
	CHECK(memcmp(buf, DESC, 8) == 0);
	CHECK_EQ(buf[8], 0);                                      /* nothing past 8 */
	/* TD helper: setup + data(IN, wLen) + status at ring index i. Returns after the doorbell. */
#define XFER(i, wlen) do { \
	uint32_t *q = ring + 4 * (i); \
	q[0] = 0x01000680u | 0x80u; q[1] = (uint32_t)(wlen) << 16; q[2] = 8; q[3] = (FX_TRB_SETUP << 10) | (1u << 6) | (3u << 16) | 1; \
	q[4] = (uint32_t)buf_p; q[5] = (uint32_t)(buf_p >> 32); q[6] = (wlen); q[7] = (FX_TRB_DATA << 10) | (1u << 16) | (1u << 5) | 1; \
	q[8] = 0; q[9] = 0; q[10] = 0; q[11] = (FX_TRB_STATUS << 10) | (1u << 5) | 1; \
	WR(DB + 4 * slot, 1); } while (0)
	/* full 18-byte read (ring index 3..5) */
	memset(buf, 0, 64);
	XFER(3, 18);
	CHECK(ev_get(&e, ev)); CHECK_EQ(cc_of(ev), FX_CC_SUCCESS); CHECK_EQ(ev[2] & 0xFFFFFF, 0u);
	CHECK(ev_get(&e, ev)); CHECK_EQ(cc_of(ev), FX_CC_SUCCESS);
	CHECK(memcmp(buf, DESC, 18) == 0);
	/* short descriptor: the device returns 5 bytes, host asked for 18: Short Packet, residual 13 */
	fx_port_set_desc_len(FX, 2, 5);
	memset(buf, 0, 64);
	XFER(6, 18);
	CHECK(ev_get(&e, ev)); CHECK_EQ(cc_of(ev), FX_CC_SHORT_PACKET); CHECK_EQ(ev[2] & 0xFFFFFF, 13u);
	CHECK(ev_get(&e, ev)); CHECK_EQ(cc_of(ev), FX_CC_SUCCESS);                /* status stage still completes */
	CHECK(memcmp(buf, DESC, 5) == 0); CHECK_EQ(buf[5], 0);
	fx_port_set_desc_len(FX, 2, 18);
	/* residual fault: a residual larger than the request */
	fx_fault(FX, FX_F_XFER_RESIDUAL, 100, 1);
	XFER(9, 8);
	CHECK(ev_get(&e, ev)); CHECK_EQ(ev[2] & 0xFFFFFF, 100u); CHECK_EQ(cc_of(ev), FX_CC_SUCCESS);
	CHECK(ev_get(&e, ev)); CHECK_EQ(ev[2] & 0xFFFFFF, 0u);                    /* one-shot */
	/* scripted transfer error code */
	fx_script_xfer(FX, FX_CC_USB_TRANSACTION, 1);
	XFER(12, 8);
	CHECK(ev_get(&e, ev)); CHECK_EQ(cc_of(ev), FX_CC_USB_TRANSACTION);
	CHECK(ev_get(&e, ev)); CHECK_EQ(cc_of(ev), FX_CC_SUCCESS);
	CHECK_EQ(fx_get_stats(FX)->violations, expect_viol);
	if (viol_text) CHECK(has_viol(viol_text));
	CHECK_EQ(fx_get_stats(FX)->port_disable_writes, 0u);
	done();
}

static void port_cases(void)
{
	struct fx_cfg c; struct env e;
	fx_cfg_default(&c); c.port_events = 0; setup(&c, &e);
	fx_port_attach(FX, 1, FX_SPEED_HIGH, DESC);
	fx_port_set_reset(FX, 1, FX_PR_NEVER, 0);
	CHECK_EQ(bringup(&e), 0);
	WR(OP + FX_PORTSC(1), FX_PORTSC_PR | FX_PORTSC_PP);
	CHECK(!wait_clear(OP + FX_PORTSC(1), FX_PORTSC_PR, 0));
	done();
	fx_cfg_default(&c); c.port_events = 0; setup(&c, &e);
	fx_port_attach(FX, 1, FX_SPEED_FULL, DESC);
	fx_port_set_reset(FX, 1, FX_PR_FAIL, 20);
	CHECK_EQ(bringup(&e), 0);
	WR(OP + FX_PORTSC(1), FX_PORTSC_PR | FX_PORTSC_PP);
	CHECK(wait_clear(OP + FX_PORTSC(1), FX_PORTSC_PR, 0));
	CHECK_EQ(RD(OP + FX_PORTSC(1)) & (FX_PORTSC_PED | FX_PORTSC_PRC), (uint32_t)FX_PORTSC_PRC);
	/* empty port: PR write is ignored */
	WR(OP + FX_PORTSC(3), FX_PORTSC_PR | FX_PORTSC_PP);
	CHECK_EQ(RD(OP + FX_PORTSC(3)) & FX_PORTSC_PR, 0u);
	/* a read-modify-write of PORTSC disables the port: model must show it */
	fx_port_attach(FX, 2, FX_SPEED_SUPER, DESC);
	WR(OP + FX_PORTSC(2), FX_PORTSC_PR | FX_PORTSC_PP);
	CHECK(wait_clear(OP + FX_PORTSC(2), FX_PORTSC_PR, 0));
	CHECK_EQ(RD(OP + FX_PORTSC(2)) & FX_PORTSC_PED, FX_PORTSC_PED);
	WR(OP + FX_PORTSC(2), RD(OP + FX_PORTSC(2)) | FX_PORTSC_CSC);   /* the classic mistake */
	CHECK_EQ(RD(OP + FX_PORTSC(2)) & FX_PORTSC_PED, 0u);
	CHECK_EQ(fx_get_stats(FX)->port_disable_writes, 1u);
	CHECK(fx_get_stats(FX)->violations >= 1);
	done();
}

static void reset_variants(void)
{
	struct fx_cfg c; struct env e; uint32_t ev[4];
	static const struct { enum fx_reset_mode m; uint32_t ped, pls; } tab[] = {
		{ FX_PR_OK, 1, 0 }, { FX_PR_FAIL, 0, 4 }, { FX_PR_NOPED, 0, 0 }, { FX_PR_BADPLS, 1, 5 },
	};
	for (unsigned i = 0; i < 4; i++) {
		fx_cfg_default(&c); c.port_events = 0; setup(&c, &e);
		fx_port_attach(FX, 1, FX_SPEED_HIGH, DESC);
		fx_port_set_reset(FX, 1, tab[i].m, 30);
		CHECK_EQ(bringup(&e), 0);
		WR(OP + FX_PORTSC(1), FX_PORTSC_PR | FX_PORTSC_PP);
		CHECK(wait_clear(OP + FX_PORTSC(1), FX_PORTSC_PR, 0));
		uint32_t ps = RD(OP + FX_PORTSC(1));
		CHECK_EQ(ps & FX_PORTSC_PRC, FX_PORTSC_PRC);
		CHECK_EQ((ps & FX_PORTSC_PED) != 0, tab[i].ped);
		CHECK_EQ((ps >> 5) & 15, tab[i].pls);
		CHECK_EQ((ps >> 10) & 15, 3u);
		done();
	}
	/* undefined speed id after reset */
	fx_cfg_default(&c); c.port_events = 0; setup(&c, &e);
	fx_port_attach(FX, 1, FX_SPEED_FULL, DESC);
	fx_port_set_speed_after_reset(FX, 1, 6);
	CHECK_EQ(bringup(&e), 0);
	WR(OP + FX_PORTSC(1), FX_PORTSC_PR | FX_PORTSC_PP);
	CHECK(wait_clear(OP + FX_PORTSC(1), FX_PORTSC_PR, 0));
	CHECK_EQ((RD(OP + FX_PORTSC(1)) >> 10) & 15, 6u);
	done();
	/* Enable Slot with a forced literal slot id 0: success, nothing enabled */
	fx_cfg_default(&c); setup(&c, &e); CHECK_EQ(bringup(&e), 0);
	fx_script_slot_id_force(FX, 0);
	cmd_submit(&e, 0, 0, 0, FX_TRB_CMD_ENABLE_SLOT << 10); ring_cmd();
	CHECK(ev_get(&e, ev)); CHECK_EQ(cc_of(ev), FX_CC_SUCCESS); CHECK_EQ(ev[3] >> 24, 0u);
	CHECK_EQ(fx_slot_enabled(FX, 1), 0);
	cmd_submit(&e, 0, 0, 0, FX_TRB_CMD_ENABLE_SLOT << 10); ring_cmd();   /* normal allocation resumes */
	CHECK(ev_get(&e, ev)); CHECK_EQ(ev[3] >> 24, 1u);
	done();
}


/* ---- strictness added after W13's review of the xHCI core (finding 5) ---- */
static uint64_t scratch_arr_p;
static uint64_t *scratch_arr;
static int scratch_mode;
static void prerun_scratch(struct env *e)
{
	uint64_t pg_p; (void)dma(8192, &pg_p);
	uint64_t pages[4];
	for (int i = 0; i < 4; i++) { void *pg = dma(4096, &pages[i]); (void)pg; }
	scratch_arr = dma(128, &scratch_arr_p);
	if (scratch_mode == 2) { for (int i = 0; i < 3; i++) scratch_arr[1 + i] = pages[i]; e->dcbaa[0] = scratch_arr_p + 8; return; }
	switch (scratch_mode) {
	case 0: for (int i = 0; i < 3; i++) scratch_arr[i] = pages[i]; e->dcbaa[0] = scratch_arr_p; break;   /* correct */
	case 1: e->dcbaa[0] = 0; break;                                                                    /* no array */
	case 3: for (int i = 0; i < 3; i++) scratch_arr[i] = pages[i]; scratch_arr[1] += 0x200; e->dcbaa[0] = scratch_arr_p; break; /* page unaligned */
	case 4: scratch_arr[0] = pages[0]; scratch_arr[1] = pages[1]; e->dcbaa[0] = scratch_arr_p; break;        /* only 2 of 3 */
	case 5: scratch_arr[0] = pages[0]; scratch_arr[1] = pages[0]; scratch_arr[2] = pages[1]; e->dcbaa[0] = scratch_arr_p; break; /* duplicate */
	}
}

static uint32_t find_cap(uint32_t id, int *steps)
{
	uint32_t off = (RD(0x10) >> 16) * 4;
	for (int i = 0; i < 16 && off; i++) {
		uint32_t h = RD(off);
		if ((h & 0xFF) == id) { *steps = i; return off; }
		uint32_t nx = (h >> 8) & 0xFF;
		if (!nx) return 0;
		off += nx * 4;
	}
	return 0;
}

static void strictness(void)
{
	struct fx_cfg c; struct env e;
	/* scratchpad validation */
	for (scratch_mode = 0; scratch_mode <= 5; scratch_mode++) {
		fx_cfg_default(&c); c.scratchpads = 3; setup(&c, &e);
		g_prerun = prerun_scratch;
		CHECK_EQ(bringup(&e), 0);
		g_prerun = NULL;
		static const char *want[] = { NULL, "pointer is 0", "scratchpad array 0x", "controller page", "pointer is 0", "share page" };
		if (scratch_mode == 0) CHECK_EQ(fx_get_stats(FX)->violations, 0u);
		else CHECK(has_viol(want[scratch_mode]));
		done();
	}
	/* alignment of 64-bit register values */
	fx_cfg_default(&c); setup(&c, &e);
	WR(OP + FX_DCBAAP, 0x1000);
	CHECK_EQ(fx_get_stats(FX)->violations, 0u);
	WR(OP + FX_DCBAAP, 0x1020);
	CHECK_EQ(fx_get_stats(FX)->violations, 1u);
	WR(OP + FX_CRCR, 0x2000 | 1);
	CHECK_EQ(fx_get_stats(FX)->violations, 1u);
	WR(OP + FX_CRCR, 0x2010 | 1);
	CHECK_EQ(fx_get_stats(FX)->violations, 2u);
	WR(RT + FX_ERSTBA(0), 0x3000);
	CHECK_EQ(fx_get_stats(FX)->violations, 2u);
	WR(RT + FX_ERSTBA(0), 0x3010);
	CHECK_EQ(fx_get_stats(FX)->violations, 3u);
	done();
	/* ERST entry that is unaligned or too small is flagged when the controller reads it */
	fx_cfg_default(&c); setup(&c, &e); CHECK_EQ(bringup(&e), 0);
	{
		uint64_t erst_p, seg_p; uint64_t *erst = dma(64, &erst_p); uint32_t *seg = dma(64 * 16, &seg_p);
		(void)seg;
		erst[0] = seg_p + 16; erst[1] = 8;
		WR(RT + FX_ERSTSZ(0), 1); wr64(RT + FX_ERDP(0), seg_p); wr64(RT + FX_ERSTBA(0), erst_p);
		uint64_t before = fx_get_stats(FX)->violations;
		cmd_submit(&e, 0, 0, 0, FX_TRB_CMD_NOOP << 10); ring_cmd();
		CHECK(fx_get_stats(FX)->violations >= before + 2);
	}
	done();
	/* AC64 = 0 with enforcement: heap pointers above 4 GiB are violations */
	fx_cfg_default(&c); c.enforce_ac64 = 1; c.ac64 = 0; setup(&c, &e);
	CHECK_EQ(bringup(&e), 0);
	{
		uint64_t before = fx_get_stats(FX)->violations;
		WR(OP + FX_DCBAAP + 4, 1);                             /* a pointer at 4 GiB + something */
		CHECK_EQ(fx_get_stats(FX)->violations, before + 1);
	}
	done();
	fx_cfg_default(&c); c.enforce_ac64 = 1; c.ac64 = 1; setup(&c, &e);
	CHECK_EQ(bringup(&e), 0);
	WR(OP + FX_DCBAAP + 4, 1);
	CHECK_EQ(fx_get_stats(FX)->violations, 0u);
	done();
	fx_cfg_default(&c); c.enforce_ac64 = 0; c.ac64 = 0; setup(&c, &e);
	CHECK_EQ(bringup(&e), 0);
	WR(OP + FX_DCBAAP + 4, 1);
	CHECK_EQ(fx_get_stats(FX)->violations, 0u);
	done();
	/* write order of 64-bit registers (strict mode only) */
	fx_cfg_default(&c); c.strict_order = 1; setup(&c, &e);
	CHECK_EQ(bringup(&e), 0);                                  /* low then high everywhere: clean */
	CHECK_EQ(fx_get_stats(FX)->violations, 0u);
	WR(OP + FX_DCBAAP + 4, 0);                                 /* high without low */
	CHECK_EQ(fx_get_stats(FX)->violations, 1u);
	WR(OP + FX_DCBAAP, e.dcbaa_p); WR(OP + FX_DCBAAP + 4, (uint32_t)(e.dcbaa_p >> 32));
	CHECK_EQ(fx_get_stats(FX)->violations, 1u);
	WR(RT + FX_ERSTBA(0) + 4, 0);
	CHECK_EQ(fx_get_stats(FX)->violations, 2u);
	WR(RT + FX_ERDP(0) + 4, 0);
	CHECK_EQ(fx_get_stats(FX)->violations, 3u);
	WR(OP + FX_CRCR + 4, 0);
	CHECK_EQ(fx_get_stats(FX)->violations, 4u);
	done();
	fx_cfg_default(&c); c.strict_order = 0; setup(&c, &e);
	WR(OP + FX_DCBAAP + 4, 0);
	CHECK_EQ(fx_get_stats(FX)->violations, 0u);               /* off by default */
	done();
	/* xECP layouts */
	int steps = -1;
	fx_cfg_default(&c); c.legacy_handoff = 1; c.xecp_layout = 1; c.bios_release_us = 100; setup(&c, &e);
	CHECK_EQ(RD(0x3000) & 0xFF, 2u);                           /* unrelated cap first */
	uint32_t lg = find_cap(1, &steps);
	CHECK_EQ(lg, 0x3010u); CHECK_EQ(steps, 1);
	WR(lg, RD(lg) | (1u << 24));
	CHECK(wait_clear(lg, 1u << 16, 0));
	CHECK_EQ(RD(0x3004), 0x20425355u);
	done();
	fx_cfg_default(&c); c.xecp_layout = 2; setup(&c, &e);
	CHECK_EQ(RD(0x10) >> 16, 0x3000u / 4);
	CHECK_EQ(find_cap(1, &steps), 0u);                         /* no legacy capability at all */
	CHECK_EQ(find_cap(2, &steps), 0x3000u);
	done();
	fx_cfg_default(&c); c.legacy_handoff = 1; setup(&c, &e);
	CHECK_EQ(find_cap(1, &steps), 0x3000u); CHECK_EQ(steps, 0);
	done();
}

/* UNVERIFIED (from memory of xHCI 4.6.1.2, no spec text available offline): (a) CA while CRR=1 posts cc 25 (Command
 * Aborted) and then cc 24 (Command Ring Stopped), CS only cc 24, both pointing at the stopped TRB; (b) the CRCR pointer
 * is 64-byte aligned (bits 63:6), so the restart address in this test is placed at a 64-byte boundary; how a restart
 * at an unaligned TRB works on real hardware is not modelled. */
static void command_abort(void)
{
	struct fx_cfg c; struct env e; uint32_t ev[4];
	for (int use_ca = 1; use_ca >= 0; use_ca--) {
		fx_cfg_default(&c); setup(&c, &e); CHECK_EQ(bringup(&e), 0);
		/* ok command, then a stuck one, then a third queued behind it */
		for (int k = 0; k < 3; k++) {                       /* ring index 0..2 done, so the stuck TRB is index 3 and `next`
								   * index 4 = byte 64: CRCR pointers are 64-byte aligned (bits 5:4 reserved) */
			cmd_submit(&e, 0, 0, 0, FX_TRB_CMD_NOOP << 10); ring_cmd();
			CHECK(ev_get(&e, ev));
		}
		fx_fault(FX, FX_F_CMD_STUCK, 0, 1);
		uint64_t stuck = cmd_submit(&e, 0, 0, 0, FX_TRB_CMD_NOOP << 10);
		uint64_t next = cmd_submit(&e, 0, 0, 0, FX_TRB_CMD_NOOP << 10);
		ring_cmd();
		CHECK(!ev_get(&e, ev));                                          /* nothing completes */
		CHECK_EQ(H.read(H.ctx, OP + FX_CRCR, 8) & FX_CRCR_CRR, FX_CRCR_CRR);
		uint64_t done_before = fx_get_stats(FX)->cmds_done;
		ring_cmd(); ring_cmd();                                          /* doorbells while stuck do nothing */
		CHECK(!ev_get(&e, ev));
		CHECK_EQ(fx_get_stats(FX)->cmds_done, done_before);
		CHECK_EQ(fx_get_stats(FX)->violations, 0u);
		/* writing the pointer while CRR=1 without CA/CS is a violation */
		WR(OP + FX_CRCR, (uint32_t)(e.cmd_p | 1));
		CHECK_EQ(fx_get_stats(FX)->violations, 1u);
		/* abort or stop */
		WR(OP + FX_CRCR, use_ca ? (uint32_t)FX_CRCR_CA : (uint32_t)FX_CRCR_CS);
		CHECK_EQ(H.read(H.ctx, OP + FX_CRCR, 8) & (FX_CRCR_CRR | FX_CRCR_CA | FX_CRCR_CS), 0u);
		CHECK_EQ(fx_get_stats(FX)->cmd_aborts, 1u);
		if (use_ca) {
			CHECK(ev_get(&e, ev)); CHECK_EQ(cc_of(ev), FX_CC_CMD_ABORTED);
			CHECK_EQ(ev[0], (uint32_t)stuck); CHECK_EQ(((uint64_t)ev[1] << 32) | ev[0], stuck);
		}
		CHECK(ev_get(&e, ev)); CHECK_EQ(cc_of(ev), FX_CC_CMD_RING_STOPPED);
		CHECK_EQ(((uint64_t)ev[1] << 32) | ev[0], stuck);
		CHECK_EQ((ev[3] >> 10) & 63, (uint32_t)FX_TRB_EV_CMD_COMPLETION);
		CHECK(!ev_get(&e, ev));
		/* restart at the TRB after the aborted one */
		wr64(OP + FX_CRCR, next | 1);
		ring_cmd();
		CHECK(ev_get(&e, ev)); CHECK_EQ(cc_of(ev), FX_CC_SUCCESS);
		CHECK_EQ(((uint64_t)ev[1] << 32) | ev[0], next);
		done();
	}
	/* CA / CS with CRR=0 are ignored and counted */
	fx_cfg_default(&c); setup(&c, &e); CHECK_EQ(bringup(&e), 0);
	WR(OP + FX_CRCR, (uint32_t)FX_CRCR_CA);
	WR(OP + FX_CRCR, (uint32_t)FX_CRCR_CS);
	CHECK_EQ(fx_get_stats(FX)->ca_idle, 2u);
	CHECK_EQ(fx_get_stats(FX)->cmd_aborts, 0u);
	CHECK(!ev_get(&e, ev));
	CHECK_EQ(fx_get_stats(FX)->violations, 0u);
	done();
}

/* UNVERIFIED models (xHCI 4.6.1.2 from memory): a command whose completion is lost / arrives while CA is written. */
static void abort_races(void)
{
	struct fx_cfg c; struct env e; uint32_t ev[4];
	/* (A) executed, event lost, ring idle: CA is accepted but nothing is posted (no cc 24) */
	fx_cfg_default(&c); setup(&c, &e); CHECK_EQ(bringup(&e), 0);
	fx_fault(FX, FX_F_NO_CMD_EVENT, 0, 1);
	uint64_t at = cmd_submit(&e, 0, 0, 0, FX_TRB_CMD_ENABLE_SLOT << 10); ring_cmd();
	CHECK(!ev_get(&e, ev));
	CHECK_EQ(fx_slot_enabled(FX, 1), 1);                           /* it did execute */
	CHECK_EQ(H.read(H.ctx, OP + FX_CRCR, 8) & FX_CRCR_CRR, 0u);    /* ring idle */
	WR(OP + FX_CRCR, (uint32_t)FX_CRCR_CA);
	CHECK(!ev_get(&e, ev));
	CHECK_EQ(fx_get_stats(FX)->ca_idle, 1u); CHECK_EQ(fx_get_stats(FX)->cmd_aborts, 0u);
	cmd_submit(&e, 0, 0, 0, FX_TRB_CMD_ENABLE_SLOT << 10); ring_cmd();
	CHECK(ev_get(&e, ev)); CHECK_EQ(ev[3] >> 24, 2u);                /* slot 1 is taken: the lost command really ran */
	(void)at;
	CHECK_EQ(fx_get_stats(FX)->violations, 0u);
	done();
	/* (B) race: the Enable Slot completion is posted at the moment CA is written */
	fx_cfg_default(&c); setup(&c, &e); CHECK_EQ(bringup(&e), 0);
	fx_fault(FX, FX_F_CMD_EVENT_AT_CA, 0, 1);
	at = cmd_submit(&e, 0, 0, 0, FX_TRB_CMD_ENABLE_SLOT << 10); ring_cmd();
	CHECK(!ev_get(&e, ev));                                         /* looks lost to the driver */
	CHECK_EQ(fx_slot_enabled(FX, 1), 1);
	WR(OP + FX_CRCR, (uint32_t)FX_CRCR_CA);
	CHECK(ev_get(&e, ev)); CHECK_EQ(cc_of(ev), FX_CC_SUCCESS); CHECK_EQ(ev[3] >> 24, 1u);
	CHECK_EQ(((uint64_t)ev[1] << 32) | ev[0], at);
	CHECK(!ev_get(&e, ev));                                         /* ring idle: no cc 25, no cc 24 */
	CHECK_EQ(fx_get_stats(FX)->ca_idle, 1u); CHECK_EQ(fx_get_stats(FX)->cmd_aborts, 0u);
	CHECK_EQ(fx_get_stats(FX)->violations, 0u);
	done();
}

static void access_rules(void)
{
	struct fx_cfg c; struct env e;
	fx_cfg_default(&c); setup(&c, &e);
	H.read(H.ctx, OP + FX_USBSTS, 8);                      /* 64-bit access to a 32-bit register */
	H.read(H.ctx, OP + FX_USBSTS, 2);                      /* sub-dword read outside CAPLENGTH/HCIVERSION */
	H.write(H.ctx, OP + FX_USBCMD, 2, 1);                  /* sub-dword write */
	CHECK_EQ(fx_get_stats(FX)->bad_width, 3u);
	CHECK_EQ(H.read(H.ctx, OP + FX_CRCR, 8) & 0xF, 0u);    /* 64-bit read of a 64-bit register is fine */
	CHECK_EQ(fx_get_stats(FX)->bad_width, 3u);
	CHECK_EQ(H.read(H.ctx, 0x0, 1), 0x20u);                /* CAPLENGTH byte */
	uint32_t before = fx_get_stats(FX)->bad_offset;
	RD(OP + 0x200);
	CHECK_EQ(fx_get_stats(FX)->bad_offset, before + 1);
	/* 64-bit write and two 32-bit halves reach the same register */
	H.write(H.ctx, OP + FX_DCBAAP, 8, 0x1234567000ull);
	CHECK_EQ(fx_peek_op(FX, FX_DCBAAP), 0x34567000u);
	CHECK_EQ(fx_peek_op(FX, FX_DCBAAP + 4), 0x12u);
	WR(OP + FX_DCBAAP, 0xFFFFFFFFu); WR(OP + FX_DCBAAP + 4, 0);
	CHECK_EQ(fx_peek_op(FX, FX_DCBAAP), 0xFFFFFFC0u);       /* low 6 bits are reserved */
	done();
}

static void runaway(void)
{
	pid_t p = fork();
	if (p == 0) {
		struct fx_cfg c; struct env e;
		fx_cfg_default(&c); c.max_accesses = 1000; c.hcrst_us = 0xFFFFFFFFu;
		setup(&c, &e);
		WR(OP + FX_USBCMD, FX_CMD_HCRST);
		for (;;) (void)RD(OP + FX_USBCMD);                  /* an unbounded poll */
	}
	int st = 0; waitpid(p, &st, 0);
	CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 3);
}

int main(void)
{
	FBT_BEGIN("fakexhci model (reference driver written from the spec)");
	caps_and_reset();
	legacy_handoff();
	commands_and_rings();
	port_cases();
	reset_variants();
	strictness();
	command_abort();
	abort_races();
	access_rules();
	enum_device(0, FX_SPEED_HIGH, 64, FX_SPEED_HIGH, 0, NULL);
	enum_device(1, FX_SPEED_SUPER, 512, FX_SPEED_SUPER, 0, NULL);
	enum_device(0, FX_SPEED_HIGH, 64, FX_SPEED_FULL, 1, "slot speed");        /* slot context speed != port speed */
	enum_device(0, FX_SPEED_SUPER, 64, FX_SPEED_SUPER, 1, "SuperSpeed");      /* SS needs EP0 max packet 512 */
	enum_device(0, FX_SPEED_HIGH, 8, FX_SPEED_HIGH, 1, "High-Speed");
	runaway();
	return FBT_END();
}
