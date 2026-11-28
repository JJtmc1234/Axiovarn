/* SPDX-License-Identifier: MIT */
/* MOCK: xhci_ring.c against a minimal fake xHCI controller (ring_fake.c). Not hardware. Owner: L01-W06. */
/* AXSRC: kernel/drivers/usb/xhci_ring.c tests/host/xhci/ring_mem.c tests/host/xhci/ring_fake.c */
/* AXFLAGS: -Ikernel/drivers/usb */
#include <stdio.h>
#include <string.h>
#include <ax/dma.h>
#include "ring_fake.h"

static int pass_n, fail_n;
#define CHECK(c) do { if (c) pass_n++; else { fail_n++; printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { unsigned long long _a = (unsigned long long)(a), _b = (unsigned long long)(b); \
	if (_a == _b) pass_n++; else { fail_n++; \
	printf("  FAIL %s:%d: %s == %s (got 0x%llx, want 0x%llx)\n", __FILE__, __LINE__, #a, #b, _a, _b); } } while (0)

struct T { struct rf *f; struct ax_xhci x; struct xhci_rings *r; };

static uint64_t g_bus_off;                                    /* survives rfmem_reset: set by a test that wants bus != phys */
static int setup(struct T *t, u32 cmd_n, u32 ev_n)
{
	rfmem_reset(); rfmem.bus_off = g_bus_off;
	t->f = rf_new();
	rf_attach(t->f, &t->x);
	int rc = xhci_rings_init(&t->x, cmd_n, ev_n);
	t->r = XHCI_RINGS(&t->x);
	return rc;
}
static void teardown(struct T *t)
{
	CHECK_EQ(t->f->n_zero_trb, 0);                                 /* the controller never ran an unwritten TRB */
	CHECK_EQ(t->f->n_bad_dma, 0);                                  /* every address given to the controller was inside a DMA block */
	xhci_rings_free(&t->x);
	CHECK_EQ(rfmem.live, 0);
	CHECK_EQ(rfmem.allocs, rfmem.frees);
	rf_free(t->f);
}
static struct xhci_trb mkcmd(u32 type, u32 slot) { struct xhci_trb c = {0, 0, 0, XHCI_TRB_MK(type, 0) | (slot << 24)}; return c; }
static int noop(struct T *t, struct xhci_trb *comp) { struct xhci_trb c = mkcmd(XHCI_CMD_NOOP, 0); return xhci_cmd(&t->x, &c, comp); }
static struct xhci_trb ev_of(u32 type, u32 slot, u32 ep, u32 cc, u64 param)
{
	struct xhci_trb e = {(u32)param, (u32)(param >> 32), cc << 24, XHCI_TRB_MK(type, 0) | (slot << 24) | (ep << 16)};
	return e;
}
static unsigned cb_count; static u8 cb_last;
static void port_cb(void *ctx, u8 port) { (void)ctx; cb_count++; cb_last = port; }

static void test_init(void)
{
	printf(" init\n");
	struct T t;
	CHECK_EQ(setup(&t, 16, 16), 0);
	struct xhci_rings *r = t.r;
	CHECK_EQ(t.f->crcr, xhci_ring_phys(r->cmd) | 1);
	CHECK_EQ(t.f->erstsz, 1);
	CHECK_EQ(t.f->erdp, r->ev_phys);
	CHECK_EQ(t.f->erstba, r->erst_phys);
	CHECK_EQ(r->erst[0].param_lo, (u32)r->ev_phys);
	CHECK_EQ(r->erst[0].param_hi, (u32)(r->ev_phys >> 32));
	CHECK_EQ(r->erst[0].status, 16);
	CHECK_EQ(t.f->log[t.f->nlog - 1].off, t.x.rt_off + 0x34);     /* ERSTBA (high half) is the very last write */
	CHECK_EQ(t.f->log[t.f->nlog - 2].off, t.x.rt_off + 0x30);
	CHECK_EQ(xhci_ring_phys(r->cmd) & 63, 0);
	CHECK_EQ(r->ev_phys & 63, 0);
	CHECK_EQ(r->erst_phys & 63, 0);
	CHECK_EQ(rfmem.last_flags, 0);                                 /* ac64: no 32-bit restriction */
	CHECK_EQ(xhci_ring_cycle(r->cmd), 1);
	CHECK_EQ(r->ev_ccs, 1);
	CHECK_EQ(r->cmd_timeout_us, 5000000);
	teardown(&t);
	CHECK(t.x.rings == NULL);
	xhci_rings_free(&t.x);                                         /* second free is harmless */

	rfmem_reset(); t.f = rf_new(); rf_attach(t.f, &t.x); t.x.ac64 = false;
	CHECK_EQ(xhci_rings_init(&t.x, 16, 16), 0);
	CHECK_EQ(rfmem.last_flags, AX_DMA_32BIT);                      /* controller without AC64: 32-bit memory */
	xhci_rings_free(&t.x); rf_free(t.f);

	/* bad arguments, double init, running controller */
	rfmem_reset(); t.f = rf_new(); rf_attach(t.f, &t.x);
	CHECK_EQ(xhci_rings_init(&t.x, 8, 16), XHCI_E_BADARG);
	CHECK_EQ(xhci_rings_init(&t.x, 16, 300), XHCI_E_BADARG);
	CHECK_EQ(xhci_rings_init(NULL, 16, 16), XHCI_E_BADARG);
	t.f->crr = 1;
	CHECK_EQ(xhci_rings_init(&t.x, 16, 16), XHCI_E_BUSY);
	CHECK_EQ(rfmem.allocs, 0);
	t.f->crr = 0;
	CHECK_EQ(xhci_rings_init(&t.x, 16, 16), 0);
	CHECK_EQ(xhci_rings_init(&t.x, 16, 16), XHCI_E_BADARG);
	xhci_rings_free(&t.x); rf_free(t.f);
	CHECK_EQ(rfmem.live, 0);

	/* every allocation point can fail without leaking */
	for (int fail_at = 0; fail_at < 5; fail_at++) {
		rfmem_reset(); t.f = rf_new(); rf_attach(t.f, &t.x);
		rfmem.fail_after = fail_at;
		int rc = xhci_rings_init(&t.x, 16, 16);
		if (fail_at < 3) { CHECK_EQ(rc, XHCI_E_NOMEM); CHECK(t.x.rings == NULL); }
		else { CHECK_EQ(rc, 0); xhci_rings_free(&t.x); }
		CHECK_EQ(rfmem.live, 0);
		rf_free(t.f);
	}
	/* memory that crosses a 64 KiB boundary is refused */
	rfmem_reset(); t.f = rf_new(); rf_attach(t.f, &t.x);
	rfmem.force_cross = 1;
	CHECK_EQ(xhci_rings_init(&t.x, 256, 256), XHCI_E_NOMEM);
	CHECK_EQ(rfmem.live, 0);
	CHECK(xhci_ring_new(&t.x, 256) == NULL);
	rf_free(t.f);
}

static void test_cmd_basic(void)
{
	printf(" command completes, ERDP\n");
	struct T t; setup(&t, 16, 16);
	struct xhci_trb comp;
	u64 first = xhci_ring_phys(t.r->cmd);
	CHECK_EQ(noop(&t, &comp), 0);
	CHECK_EQ(XHCI_TRB_TYPE(comp.control), XHCI_EV_CMD_COMPLETE);
	CHECK_EQ(XHCI_TRB_CC(comp.status), 1);
	CHECK_EQ((u64)comp.param_lo | ((u64)comp.param_hi << 32), first);
	CHECK_EQ(t.f->n_db0, 1);
	CHECK_EQ(t.f->erdp, (t.r->ev_phys + 16) | 8);                 /* advanced by one TRB, EHB set */
	CHECK_EQ(t.f->n_erdp_no_ehb, 0);
	CHECK_EQ(t.f->n_erdp_outside, 0);
	CHECK_EQ(t.r->cmd_pending_phys, 0);
	CHECK_EQ(t.r->n_cmd_ok, 1);
	CHECK_EQ(noop(&t, NULL), 0);                                   /* completion pointer is optional */
	CHECK_EQ(t.f->n_cmds, 2);
	teardown(&t);
}

static void test_cmd_ring_wrap(void)
{
	printf(" command ring wrap and cycle toggling\n");
	struct T t; setup(&t, 16, 64);
	struct xhci_ring *cr = t.r->cmd;
	CHECK_EQ(xhci_ring_free_trbs(cr), 15);
	for (int i = 1; i <= 50; i++) {
		CHECK_EQ(noop(&t, NULL), 0);
		if (i == 15) {                                              /* the pass is complete: Link TRB published with cycle 1 */
			CHECK_EQ(xhci_ring_cycle(cr), 0);
			CHECK_EQ(xhci_ring_enq_phys(cr), xhci_ring_phys(cr));
			volatile struct xhci_trb *lk = (volatile struct xhci_trb *)(uintptr_t)(xhci_ring_phys(cr) + 15 * 16);
			CHECK_EQ(lk->control & 1, 1);
			CHECK(lk->control & XHCI_TRB_LINK_TC);
			CHECK_EQ(XHCI_TRB_TYPE(lk->control), XHCI_TRB_LINK);
			CHECK_EQ(lk->param_lo, (u32)xhci_ring_phys(cr));
		}
		if (i == 16) {                                              /* second pass writes cycle 0 */
			volatile struct xhci_trb *t0 = (volatile struct xhci_trb *)(uintptr_t)xhci_ring_phys(cr);
			CHECK_EQ(t0->control & 1, 0);
		}
		if (i == 30) {
			volatile struct xhci_trb *lk = (volatile struct xhci_trb *)(uintptr_t)(xhci_ring_phys(cr) + 15 * 16);
			CHECK_EQ(lk->control & 1, 0);                           /* second pass: Link cycle 0 */
			CHECK_EQ(xhci_ring_cycle(cr), 1);
		}
	}
	CHECK_EQ(t.f->n_cmds, 50);
	CHECK_EQ(t.f->n_links, 3);                                     /* the controller really followed 3 Link TRBs */
	CHECK_EQ(t.f->n_toggles, 3);
	CHECK_EQ(xhci_ring_cycle(cr), 0);
	CHECK_EQ(xhci_ring_enq_phys(cr), xhci_ring_phys(cr) + 5 * 16);
	CHECK_EQ(t.r->n_timeouts, 0);
	teardown(&t);
}

static void test_event_ring_wrap(void)
{
	printf(" event ring wrap\n");
	struct T t; setup(&t, 64, 16);
	for (int i = 0; i < 50; i++) CHECK_EQ(noop(&t, NULL), 0);
	CHECK_EQ(t.r->n_events, 50);
	CHECK_EQ(t.r->ev_deq, 50 % 16);
	CHECK_EQ(t.r->ev_ccs, 0);                                      /* 3 wraps: 1 -> 0 -> 1 -> 0 */
	CHECK_EQ(t.f->pcs, t.r->ev_ccs);
	CHECK_EQ(t.f->erdp, (t.r->ev_phys + (u64)(50 % 16) * 16) | 8);
	CHECK_EQ(t.f->n_erdp_outside, 0);
	CHECK_EQ(t.f->n_ev_full, 0);
	/* a burst that straddles the end of the ring */
	for (u32 p = 1; p <= 12; p++) CHECK_EQ(rf_post(t.f, ev_of(XHCI_EV_PORT_STATUS, 0, 0, 1, (u64)p << 24)), 0);
	CHECK_EQ(xhci_events_drain(&t.x), 12);
	CHECK_EQ(t.r->ev_deq, (50 + 12) % 16);
	CHECK_EQ(t.f->pcs, t.r->ev_ccs);
	u8 ports[16]; CHECK_EQ(xhci_port_events_take(&t.x, ports, 16), 12);
	CHECK_EQ(ports[0], 1); CHECK_EQ(ports[11], 12);
	CHECK_EQ(xhci_events_drain(&t.x), 0);
	CHECK_EQ(noop(&t, NULL), 0);                                   /* still fully usable after wrapping */
	teardown(&t);
}

static void test_bad_completion(void)
{
	printf(" bad completion codes and slot ids\n");
	struct T t; setup(&t, 16, 16);
	struct xhci_trb comp;
	CHECK_EQ(strcmp(xhci_cc_name(17), "parameter error"), 0);
	CHECK_EQ(strcmp(xhci_cc_name(99), "unknown"), 0);
	CHECK_EQ(xhci_cc_to_err(1), 0);
	CHECK_EQ(xhci_cc_to_err(9), XHCI_E_NOSLOTS);
	CHECK_EQ(xhci_cc_to_err(6), XHCI_E_CC);

	unsigned lines = rf_printk_lines_get();
	t.f->script_cc = 17; t.f->script_cc_n = 1;
	CHECK_EQ(noop(&t, &comp), XHCI_E_CC);
	CHECK_EQ(XHCI_TRB_CC(comp.status), 17);                        /* raw code stays visible to the caller */
	CHECK_EQ(t.r->n_cmd_fail, 1);
	CHECK(rf_printk_lines_get() > lines);                          /* the failure was logged */
	CHECK_EQ(noop(&t, &comp), 0);                                  /* the ring keeps working */

	struct xhci_trb en = mkcmd(XHCI_CMD_ENABLE_SLOT, 0);
	t.f->script_cc = 9; t.f->script_cc_n = 1;
	CHECK_EQ(xhci_cmd(&t.x, &en, &comp), XHCI_E_NOSLOTS);
	CHECK_EQ(xhci_cmd(&t.x, &en, &comp), 0);
	CHECK_EQ(XHCI_TRB_SLOT(comp.control), 1);
	CHECK_EQ(xhci_cmd(&t.x, &en, &comp), 0);
	CHECK_EQ(XHCI_TRB_SLOT(comp.control), 2);
	t.f->slot_override = 0;
	CHECK_EQ(xhci_cmd(&t.x, &en, &comp), XHCI_E_PROTO);            /* slot 0 is never valid */
	t.f->slot_override = 9;                                        /* max_slots is 8 */
	CHECK_EQ(xhci_cmd(&t.x, &en, &comp), XHCI_E_PROTO);
	t.f->slot_override = 8;
	CHECK_EQ(xhci_cmd(&t.x, &en, &comp), 0);
	t.x.max_slots_en = 4;                                          /* CONFIG enabled only 4 of the 8 hardware slots */
	t.f->slot_override = 5;
	CHECK_EQ(xhci_cmd(&t.x, &en, &comp), XHCI_E_PROTO);            /* valid for the hardware, not for what we enabled */
	t.f->slot_override = 4;
	CHECK_EQ(xhci_cmd(&t.x, &en, &comp), 0);
	struct xhci_xfer_result xr0;
	CHECK_EQ(xhci_xfer_wait(&t.x, 5, 1, &xr0, 1), XHCI_E_BADARG);
	t.x.max_slots_en = 8;

	struct xhci_cmd_result res;
	t.f->slot_override = -1;
	t.f->script_cc = 7; t.f->script_cc_n = 1;
	CHECK_EQ(xhci_cmd_submit(&t.x, 0, 0, XHCI_TRB_MK(XHCI_CMD_NOOP, 0), &res, 0), XHCI_E_CC);
	CHECK_EQ(res.cc, 7);
	CHECK_EQ(xhci_cmd_submit(&t.x, 0, 0, XHCI_TRB_MK(XHCI_CMD_ENABLE_SLOT, 0), &res, 100), 0);
	CHECK_EQ(res.cc, 1); CHECK(res.slot_id >= 1);
	CHECK_EQ(t.f->n_bad_width, 0);                                 /* only 32-bit register accesses, as agreed */
	CHECK_EQ(t.r->cmd_timeout_us, 5000000);                        /* per-call timeout does not stick */
	teardown(&t);
}

static void test_timeout(void)
{
	printf(" timeout, busy, late completion\n");
	struct T t; setup(&t, 16, 16);
	t.r->cmd_timeout_us = 1000;                                    /* 51 poll steps of 20 us */
	t.f->swallow_n = 1;
	CHECK_EQ(noop(&t, NULL), XHCI_E_TIMEOUT);
	CHECK_EQ(t.f->delay_calls, 51);                                /* bounded, and exactly as many steps as the timeout */
	CHECK_EQ(t.r->n_timeouts, 1);
	CHECK(t.r->cmd_pending_phys != 0);
	u64 late = t.r->cmd_pending_phys;
	unsigned long d0 = t.f->delay_calls;
	CHECK_EQ(noop(&t, NULL), XHCI_E_BUSY);                         /* the earlier command is still outstanding */
	CHECK(t.f->delay_calls - d0 <= 2);                             /* ...and the ring is known to be wedged: no second timeout */
	CHECK_EQ(t.f->n_cmds, 1);                                      /* and the second command was NOT submitted */
	CHECK_EQ(t.f->n_db0, 1);
	CHECK_EQ(rf_post(t.f, ev_of(XHCI_EV_CMD_COMPLETE, 0, 0, 1, late)), 0);   /* the controller finally answers */
	CHECK_EQ(noop(&t, NULL), 0);
	CHECK_EQ(t.r->cmd_pending_phys, 0);
	CHECK_EQ(t.r->n_stale_cmd, 1);
	CHECK_EQ(t.f->n_cmds, 2);
	CHECK_EQ(noop(&t, NULL), 0);
	/* a late completion that is found while draining (not inside xhci_cmd) clears the pending command too */
	t.f->swallow_n = 1;
	CHECK_EQ(noop(&t, NULL), XHCI_E_TIMEOUT);
	CHECK(t.r->cmd_pending_phys != 0);
	CHECK_EQ(rf_post(t.f, ev_of(XHCI_EV_CMD_COMPLETE, 0, 0, 1, t.r->cmd_pending_phys)), 0);
	CHECK_EQ(xhci_events_drain(&t.x), 1);
	CHECK_EQ(t.r->cmd_pending_phys, 0);
	unsigned long dd = t.f->delay_calls;
	CHECK_EQ(noop(&t, NULL), 0);
	CHECK_EQ(t.f->delay_calls, dd);                                /* no waiting for the old command: it is already resolved */
	/* transfer wait times out too, in bounded steps */
	unsigned long d1 = t.f->delay_calls;
	struct xhci_xfer_result xr;
	CHECK_EQ(xhci_xfer_wait(&t.x, 1, 1, &xr, 1), XHCI_E_TIMEOUT);
	CHECK_EQ(t.f->delay_calls - d1, 51);
	/* the hard iteration cap holds for absurd timeouts */
	t.r->cmd_timeout_us = 0xFFFFFFFFu;
	t.f->swallow_n = 1; d1 = t.f->delay_calls;
	CHECK_EQ(noop(&t, NULL), XHCI_E_TIMEOUT);
	CHECK(t.f->delay_calls - d1 <= 3100000);                       /* iteration cap above the 60 s maximum */
	teardown(&t);
}

static void test_bad_cycle(void)
{
	printf(" wrong cycle bit is not an event\n");
	struct T t; setup(&t, 16, 16);
	struct xhci_trb ev, e = ev_of(XHCI_EV_PORT_STATUS, 0, 0, 1, 5ull << 24);
	t.f->ev = NULL; (void)rf_post(t.f, e);                         /* learn the ring, post one valid event, then undo */
	t.r->ev[0].control = 0; t.f->n_erdp_writes = 0;                /* TRB 0 now carries cycle 0, expected 1 */
	CHECK_EQ(xhci_event_next(&t.x, &ev), 0);
	CHECK_EQ(t.r->ev_deq, 0);
	CHECK_EQ(t.f->n_erdp_writes, 0);                               /* ERDP untouched */
	CHECK_EQ(t.r->n_events, 0);
	t.r->ev[0].control = XHCI_TRB_MK(XHCI_EV_PORT_STATUS, 0) | 1;
	CHECK_EQ(xhci_event_next(&t.x, &ev), 1);
	CHECK_EQ(t.r->ev_deq, 1);
	CHECK_EQ(t.f->n_erdp_writes, 1);
	CHECK_EQ(xhci_event_next(&t.x, NULL), 0);
	teardown(&t);
}

static void test_unexpected_events(void)
{
	printf(" unexpected events\n");
	struct T t; setup(&t, 16, 64);
	struct xhci_trb comp;
	/* port status changes: bitmap + callback, port 0 dropped */
	cb_count = 0; xhci_set_port_cb(&t.x, port_cb, NULL);
	rf_post(t.f, ev_of(XHCI_EV_PORT_STATUS, 0, 0, 1, 3ull << 24));
	rf_post(t.f, ev_of(XHCI_EV_PORT_STATUS, 0, 0, 1, 0));
	rf_post(t.f, ev_of(XHCI_EV_PORT_STATUS, 0, 0, 1, 255ull << 24));
	rf_post(t.f, ev_of(XHCI_EV_PORT_STATUS, 0, 0, 1, 3ull << 24));        /* duplicate: coalesces in the bitmap */
	CHECK_EQ(noop(&t, &comp), 0);                                  /* a command in flight does not lose them */
	CHECK_EQ(cb_count, 3); CHECK_EQ(cb_last, 3);
	u8 ports[8];
	CHECK_EQ(xhci_port_events_take(&t.x, ports, 8), 2);
	CHECK_EQ(ports[0], 3); CHECK_EQ(ports[1], 255);
	CHECK_EQ(xhci_port_events_take(&t.x, ports, 8), 0);
	CHECK_EQ(t.r->n_unexpected, 1);
	xhci_set_port_cb(&t.x, NULL, NULL);

	/* unknown / uninteresting types are consumed and counted, never fatal */
	u32 types[] = { XHCI_EV_BW_REQUEST, XHCI_EV_DOORBELL, XHCI_EV_HOST_CTRL, XHCI_EV_DEV_NOTIFY, XHCI_EV_MFINDEX_WRAP, 0, 63 };
	for (unsigned i = 0; i < sizeof types / sizeof *types; i++) rf_post(t.f, ev_of(types[i], 1, 1, 1, 0));
	CHECK_EQ(xhci_events_drain(&t.x), 7);
	CHECK_EQ(t.r->n_unknown_type, 7);

	/* command completions that do not belong to us */
	u64 base = xhci_ring_phys(t.r->cmd);
	rf_post(t.f, ev_of(XHCI_EV_CMD_COMPLETE, 0, 0, 1, 0x1234));           /* outside the ring */
	rf_post(t.f, ev_of(XHCI_EV_CMD_COMPLETE, 0, 0, 1, base + 1));         /* misaligned */
	rf_post(t.f, ev_of(XHCI_EV_CMD_COMPLETE, 0, 0, 1, base + 15 * 16));   /* the Link TRB never completes */
	rf_post(t.f, ev_of(XHCI_EV_CMD_COMPLETE, 0, 0, 1, base + 3 * 16));    /* real TRB address, not pending: stale */
	CHECK_EQ(noop(&t, &comp), 0);                                  /* ...and none of them satisfies or breaks the real one */
	CHECK_EQ(t.r->n_bad_ptr, 3);
	CHECK_EQ(t.r->n_stale_cmd, 1);

	/* transfer events: bad slot ids dropped, others stashed and handed out by xhci_xfer_wait */
	rf_post(t.f, ev_of(XHCI_EV_TRANSFER, 0, 1, 1, 0x100));
	rf_post(t.f, ev_of(XHCI_EV_TRANSFER, 9, 1, 1, 0x100));
	rf_post(t.f, ev_of(XHCI_EV_TRANSFER, 2, 1, 1, 0x200));
	rf_post(t.f, ev_of(XHCI_EV_TRANSFER, 3, 2, 13, 0x300));
	CHECK_EQ(xhci_events_drain(&t.x), 4);
	CHECK_EQ(t.r->n_bad_slot, 2);
	CHECK_EQ(t.r->xfer_count, 2);
	struct xhci_xfer_result xr;
	CHECK_EQ(xhci_xfer_wait(&t.x, 3, 2, &xr, 1), 0);
	CHECK_EQ(xr.cc, 13); CHECK_EQ(xr.slot, 3); CHECK_EQ(xr.dci, 2); CHECK_EQ(xr.trb_phys, 0x300);
	CHECK_EQ(xhci_xfer_wait(&t.x, 2, 1, &xr, 1), 0);
	CHECK_EQ(xr.cc, 1); CHECK_EQ(xr.trb_phys, 0x200);
	CHECK_EQ(t.r->xfer_count, 0);

	/* the awaited event arrives behind unrelated ones: those are stashed, not lost */
	rf_post(t.f, ev_of(XHCI_EV_TRANSFER, 1, 1, 1, 0xA1));
	rf_post(t.f, ev_of(XHCI_EV_TRANSFER, 1, 2, 1, 0xA2));
	rf_post(t.f, ev_of(XHCI_EV_TRANSFER, 1, 3, 1, 0xA3));
	CHECK_EQ(xhci_xfer_wait(&t.x, 1, 3, &xr, 1), 0);
	CHECK_EQ(xr.trb_phys, 0xA3);
	CHECK_EQ(xhci_xfer_wait(&t.x, 1, 2, &xr, 1), 0);
	CHECK_EQ(xr.trb_phys, 0xA2);
	CHECK_EQ(xhci_xfer_wait(&t.x, 1, 1, &xr, 1), 0);
	CHECK_EQ(xr.trb_phys, 0xA1);
	CHECK_EQ(xhci_xfer_wait(&t.x, 1, 1, &xr, 1), XHCI_E_TIMEOUT);

	/* stash overflow drops and counts, never overruns */
	for (int i = 0; i < 40; i++) rf_post(t.f, ev_of(XHCI_EV_TRANSFER, 1, 1, 1, 0x1000 + i));
	xhci_events_drain(&t.x);
	CHECK_EQ(t.r->xfer_count, XHCI_STASH_XFER);
	CHECK_EQ(t.r->n_stash_drop, 8);
	for (u32 i = 0; i < XHCI_STASH_XFER; i++) {
		CHECK_EQ(xhci_xfer_wait(&t.x, 1, 1, &xr, 1), 0);
		CHECK_EQ(xr.trb_phys, 0x1000 + i);                         /* FIFO order kept */
	}
	/* argument checks */
	CHECK_EQ(xhci_xfer_wait(&t.x, 0, 1, &xr, 1), XHCI_E_BADARG);
	CHECK_EQ(xhci_xfer_wait(&t.x, 9, 1, &xr, 1), XHCI_E_BADARG);
	CHECK_EQ(xhci_xfer_wait(&t.x, 1, 0, &xr, 1), XHCI_E_BADARG);
	CHECK_EQ(xhci_xfer_wait(&t.x, 1, 32, &xr, 1), XHCI_E_BADARG);
	CHECK_EQ(xhci_xfer_wait(NULL, 1, 1, &xr, 1), XHCI_E_BADARG);
	teardown(&t);
}

static void test_ring_api(void)
{
	printf(" producer ring API\n");
	struct T t; setup(&t, 16, 16);
	CHECK(xhci_ring_new(&t.x, 8) == NULL);
	CHECK(xhci_ring_new(&t.x, 257) == NULL);
	CHECK(xhci_ring_new(NULL, 16) == NULL);
	struct xhci_ring *r = xhci_ring_new(&t.x, 16);
	CHECK(r != NULL);
	u64 ph = 0;
	CHECK_EQ(xhci_ring_enqueue(NULL, 0, 0, XHCI_TRB_MK(XHCI_TRB_NORMAL, 0), NULL), XHCI_E_BADARG);
	CHECK_EQ(xhci_ring_enqueue(r, 0, 0, XHCI_TRB_MK(XHCI_TRB_LINK, 0), NULL), XHCI_E_BADARG);
	CHECK_EQ(xhci_ring_enqueue(r, 0, 0, XHCI_TRB_MK(XHCI_EV_TRANSFER, 0), NULL), XHCI_E_BADARG);
	CHECK_EQ(xhci_ring_enqueue(r, 0, 0, 0, NULL), XHCI_E_BADARG);
	for (u32 i = 0; i < 15; i++) {
		CHECK_EQ(xhci_ring_enqueue(r, 0x1000 + i, 8, XHCI_TRB_MK(XHCI_TRB_NORMAL, 0), &ph), 0);
		CHECK_EQ(ph, xhci_ring_phys(r) + i * 16);
		volatile struct xhci_trb *tb = (volatile struct xhci_trb *)(uintptr_t)ph;
		CHECK_EQ(tb->param_lo, 0x1000 + i);
		CHECK_EQ(tb->status, 8);
		CHECK_EQ(tb->control & 1, 1);
	}
	CHECK_EQ(xhci_ring_free_trbs(r), 0);
	CHECK_EQ(xhci_ring_enqueue(r, 0, 0, XHCI_TRB_MK(XHCI_TRB_NORMAL, 0), NULL), XHCI_E_FULL);
	CHECK_EQ(xhci_ring_cycle(r), 0);                               /* toggled when the last slot was used */
	xhci_ring_reclaim(r);
	CHECK_EQ(xhci_ring_free_trbs(r), 15);
	/* a caller-supplied cycle bit is ignored: second pass must store 0 */
	CHECK_EQ(xhci_ring_enqueue(r, 0, 0, XHCI_TRB_MK(XHCI_TRB_NORMAL, 0) | 1, &ph), 0);
	CHECK_EQ(((volatile struct xhci_trb *)(uintptr_t)ph)->control & 1, 0);
	CHECK_EQ(ph, xhci_ring_phys(r));
	xhci_ring_free(&t.x, r);
	xhci_ring_free(&t.x, NULL);
	CHECK_EQ(xhci_ring_phys(NULL), 0);
	CHECK_EQ(xhci_ring_free_trbs(NULL), 0);

	/* command API argument checks */
	struct xhci_trb bad;
	u32 bad_types[] = { 0, XHCI_TRB_LINK, XHCI_TRB_NORMAL, 8, 24, XHCI_EV_CMD_COMPLETE, 63 };
	for (unsigned i = 0; i < sizeof bad_types / sizeof *bad_types; i++) {
		bad = mkcmd(bad_types[i], 0);
		CHECK_EQ(xhci_cmd(&t.x, &bad, NULL), XHCI_E_BADARG);
	}
	CHECK_EQ(t.f->n_db0, 0);                                       /* nothing was submitted */
	CHECK_EQ(xhci_cmd(&t.x, NULL, NULL), XHCI_E_BADARG);
	CHECK_EQ(xhci_cmd(NULL, &bad, NULL), XHCI_E_BADARG);
	teardown(&t);
	bad = mkcmd(XHCI_CMD_NOOP, 0);
	CHECK_EQ(xhci_cmd(&t.x, &bad, NULL), XHCI_E_BADARG);            /* after free */
	CHECK_EQ(xhci_events_drain(&t.x), 0);
	CHECK_EQ(xhci_port_events_take(&t.x, NULL, 4), 0);
}

static void test_dead_controller(void)
{
	printf(" dead controller: no doorbell, one log line, bounded\n");
	struct T t; setup(&t, 16, 16);
	struct xhci_trb comp;
	CHECK_EQ(noop(&t, &comp), 0);
	CHECK_EQ(xhci_ctrl_check(&t.x, "test"), 0);
	CHECK_EQ(xhci_ctrl_check(NULL, "test"), XHCI_E_BADARG);

	/* halted (HCH) before the call: refused, nothing enqueued, doorbell never rung, one log line for the episode */
	unsigned db0 = t.f->n_db0, lines = rf_printk_lines_get();
	u64 enq = xhci_ring_enq_phys(t.r->cmd);
	t.f->usbsts = 1;
	CHECK_EQ(noop(&t, &comp), XHCI_E_DEAD);
	CHECK_EQ(noop(&t, &comp), XHCI_E_DEAD);
	CHECK_EQ(xhci_ctrl_check(&t.x, "test"), XHCI_E_DEAD);
	CHECK_EQ(t.f->n_db0, db0);
	CHECK_EQ(xhci_ring_enq_phys(t.r->cmd), enq);
	CHECK_EQ(rf_printk_lines_get() - lines, 1);
	CHECK_EQ(t.f->n_cmd_stalls >= 1000, 0);
	struct xhci_xfer_result xr;
	CHECK_EQ(xhci_xfer_wait(&t.x, 1, 1, &xr, 5000), XHCI_E_DEAD);   /* returns at once, no 5 s wait */
	CHECK_EQ(t.f->delay_calls, 0);
	/* an event stashed before the death is still delivered */
	t.f->usbsts = 0;
	rf_post(t.f, ev_of(XHCI_EV_TRANSFER, 2, 4, 1, 0x4000));
	xhci_events_drain(&t.x);
	t.f->usbsts = 1;
	CHECK_EQ(xhci_xfer_wait(&t.x, 2, 4, &xr, 5000), 0);
	CHECK_EQ(xr.trb_phys, 0x4000);
	CHECK_EQ(xhci_xfer_wait(&t.x, 2, 4, &xr, 5000), XHCI_E_DEAD);

	/* HSE, and a device that is gone (all ones) */
	t.f->usbsts = 4;
	CHECK_EQ(noop(&t, &comp), XHCI_E_DEAD);
	t.f->usbsts = 0xFFFFFFFFu;
	CHECK_EQ(noop(&t, &comp), XHCI_E_DEAD);
	CHECK_EQ(t.f->n_db0, db0);

	/* alive again: works, and a new death logs again */
	t.f->usbsts = 0;
	CHECK_EQ(noop(&t, &comp), 0);
	lines = rf_printk_lines_get();
	t.f->usbsts = 4;
	CHECK_EQ(noop(&t, &comp), XHCI_E_DEAD);
	CHECK_EQ(rf_printk_lines_get() - lines, 1);
	t.f->usbsts = 0;

	/* dies right after the doorbell: returns on the first empty poll pass, not after the 5 s timeout */
	t.f->hse_on_db0 = t.f->db0_seen + 1;
	unsigned long d0 = t.f->delay_calls; lines = rf_printk_lines_get();
	CHECK_EQ(noop(&t, &comp), XHCI_E_DEAD);
	CHECK(t.f->delay_calls - d0 <= 1);
	CHECK_EQ(rf_printk_lines_get() - lines, 1);
	CHECK_EQ(t.r->n_timeouts, 0);
	CHECK_EQ(noop(&t, &comp), XHCI_E_DEAD);                         /* still dead, nothing rung */
	CHECK_EQ(t.f->db0_seen, t.f->hse_on_db0);
	teardown(&t);
}

static void test_review_fixes(void)
{
	printf(" bus addresses, port bound, long timeout, free clears registers\n");
	struct T t; struct xhci_trb comp;
	/* bus != phys: the controller must be given bus addresses everywhere */
	g_bus_off = 1ull << 32;
	setup(&t, 16, 16);
	for (int i = 0; i < 40; i++) CHECK_EQ(noop(&t, &comp), 0);     /* wraps both rings; Link TRB and events use bus addresses */
	CHECK(xhci_ring_phys(t.r->cmd) >= (1ull << 32));
	teardown(&t); g_bus_off = 0; rfmem.bus_off = 0;

	/* port id above MaxPorts is not recorded */
	setup(&t, 16, 16); t.x.max_ports = 4;
	rf_post(t.f, ev_of(XHCI_EV_PORT_STATUS, 0, 0, 1, (u64)200 << 24));
	rf_post(t.f, ev_of(XHCI_EV_PORT_STATUS, 0, 0, 1, (u64)4 << 24));
	xhci_events_drain(&t.x);
	u8 ports[8]; CHECK_EQ(xhci_port_events_take(&t.x, ports, 8), 1); CHECK_EQ(ports[0], 4);

	/* a 30 s timeout really waits 30 s (no silent cut at 20 s) */
	struct xhci_cmd_result res; t.f->swallow_n = 1;
	unsigned long d0 = t.f->delay_calls;
	CHECK_EQ(xhci_cmd_submit(&t.x, 0, 0, XHCI_TRB_MK(XHCI_CMD_NOOP, 0), &res, 30000), XHCI_E_TIMEOUT);
	CHECK(t.f->delay_calls - d0 >= 1400000);                       /* 30 s / 20 us = 1.5 M steps */
	teardown(&t);

	/* freeing halted rings clears CRCR/ERSTBA/ERDP */
	setup(&t, 16, 16); t.f->usbsts = 1;
	xhci_rings_free(&t.x);
	CHECK_EQ(t.f->erstba, 0); CHECK_EQ(t.f->erdp, 0);
	rf_free(t.f);
}

static void test_abort(void)
{
	printf(" command abort (CRCR.CA), stage 2\n");
	struct T t; struct xhci_trb comp;
	CHECK_EQ(setup(&t, 16, 16), 0);

	/* nothing pending: returns 0 and touches nothing */
	CHECK_EQ(xhci_cmd_abort(NULL), XHCI_E_BADARG);
	CHECK_EQ(noop(&t, &comp), 0);
	unsigned w0 = t.f->nlog;
	CHECK_EQ(xhci_cmd_abort(&t.x), 0);
	CHECK_EQ(t.f->nlog, w0);
	CHECK_EQ(t.f->n_aborts + t.f->n_ca_idle, 0);

	/* a stuck command: TIMEOUT for it, BUSY for later ones, abort recovers, later commands work */
	t.f->stuck_n = 1;
	CHECK_EQ(noop(&t, &comp), XHCI_E_TIMEOUT);
	u64 stuck_trb = t.f->stuck_at;
	CHECK_EQ(t.r->cmd_pending_phys, stuck_trb);
	CHECK_EQ(noop(&t, &comp), XHCI_E_BUSY);
	unsigned long d0 = t.f->delay_calls;
	CHECK_EQ(xhci_cmd_abort(&t.x), 0);
	CHECK(t.f->delay_calls - d0 <= 3);                              /* fake stops at once: no long wait */
	CHECK_EQ(t.r->cmd_pending_phys, 0);
	CHECK_EQ(t.r->n_aborts, 1);
	CHECK_EQ(t.f->n_aborts, 1);
	CHECK_EQ(t.f->n_ca_idle, 0);
	CHECK_EQ(t.f->crr, 0);
	CHECK_EQ(t.f->n_crcr_while_crr, 0);
	CHECK_EQ(t.f->cdeq & 0x3FULL, 0);                               /* the restart address is 64-byte aligned (CRCR bits 5:0) */
	CHECK_EQ(t.f->cdeq & ~0x3FULL, xhci_ring_enq_phys(t.r->cmd) & ~0x3FULL);     /* CRCR re-written at the next free TRB */
	CHECK_EQ(t.f->ccs, xhci_ring_cycle(t.r->cmd));
	/* a late event for the aborted TRB must not satisfy the next command */
	CHECK_EQ(rf_post(t.f, ev_of(XHCI_EV_CMD_COMPLETE, 0, 0, 1, stuck_trb)), 0);
	for (int i = 0; i < 40; i++) {                                  /* wraps the 16 TRB command ring twice */
		CHECK_EQ(noop(&t, &comp), 0);
	}
	CHECK_EQ(t.f->n_crcr_while_crr, 0);
	CHECK(t.r->n_stale_cmd >= 2);                                   /* the cc 25 and the late event were routed as stale */

	/* the stuck command at every position of the 16 TRB ring: the restart pointer is always 64-byte aligned, the
	 * cycle follows the producer, and commands keep working across the Link TRB */
	teardown(&t);
	for (int k = 0; k < 20; k++) {
		CHECK_EQ(setup(&t, 16, 16), 0);
		for (int i = 0; i < k; i++) CHECK_EQ(noop(&t, &comp), 0);
		t.f->stuck_n = 1;
		CHECK_EQ(noop(&t, &comp), XHCI_E_TIMEOUT);
		unsigned l0 = rf_printk_lines_get();
		CHECK_EQ(noop(&t, &comp), XHCI_E_BUSY);
		CHECK_EQ(rf_printk_lines_get() - l0, 1);                    /* the wedge is logged once */
		t.f->ca_delay_reads = 3;                                    /* CRR stays 1 for three CRCR reads: the driver must wait */
		CHECK_EQ(xhci_cmd_abort(&t.x), 0);
		CHECK(t.f->delay_calls >= 2);
		CHECK_EQ(t.r->n_events, t.f->n_ev_posted);                  /* cc 25 AND cc 24 were both consumed */
		t.f->ca_delay_reads = 0;
		t.f->stuck_n = 1;
		CHECK_EQ(noop(&t, &comp), XHCI_E_TIMEOUT);
		l0 = rf_printk_lines_get();
		CHECK_EQ(noop(&t, &comp), XHCI_E_BUSY);
		CHECK_EQ(rf_printk_lines_get() - l0, 1);                    /* a new wedge after an abort logs again */
		CHECK_EQ(xhci_cmd_abort(&t.x), 0);
		CHECK_EQ(t.f->cdeq & 0x3FULL, 0);
		CHECK_EQ(t.f->cdeq, xhci_ring_enq_phys(t.r->cmd));
		CHECK_EQ(t.f->ccs, xhci_ring_cycle(t.r->cmd));
		for (int i = 0; i < 20; i++) CHECK_EQ(noop(&t, &comp), 0);
		CHECK_EQ(t.f->n_crcr_while_crr, 0);
		teardown(&t);
	}
	CHECK_EQ(setup(&t, 16, 16), 0);

	/* a controller that sends only cc 24 */
	t.f->ca_mode = 1; t.f->stuck_n = 1;
	CHECK_EQ(noop(&t, &comp), XHCI_E_TIMEOUT);
	CHECK_EQ(xhci_cmd_abort(&t.x), 0);
	CHECK_EQ(noop(&t, &comp), 0);
	t.f->ca_mode = 0;

	/* the completion arrived after the timeout: no CA is written, the completion is handed to the caller */
	t.f->hold_n = 1;
	CHECK_EQ(noop(&t, &comp), XHCI_E_TIMEOUT);
	rf_release(t.f);
	unsigned aborts = t.f->n_aborts + t.f->n_ca_idle;
	CHECK_EQ(xhci_cmd_abort(&t.x), XHCI_ABORT_COMPLETED);
	CHECK_EQ(t.f->n_aborts + t.f->n_ca_idle, aborts);
	CHECK_EQ(t.r->cmd_pending_phys, 0);
	struct xhci_cmd_result lr;
	CHECK_EQ(xhci_cmd_late_result(&t.x, &lr), 0);
	CHECK_EQ(lr.cc, 1);
	CHECK_EQ(noop(&t, &comp), 0);
	CHECK_EQ(xhci_cmd_abort(&t.x), 0);                              /* nothing pending: 0, and the late result is gone */
	CHECK_EQ(xhci_cmd_late_result(&t.x, &lr), XHCI_E_BADARG);

	/* the command completes just as CA lands (CA ignored): ABORT_COMPLETED with the slot id, ring usable */
	for (int mode = 4; mode <= 5; mode++) {
		t.f->ca_mode = mode; t.f->stuck_n = 1;
		CHECK_EQ(noop(&t, &comp), XHCI_E_TIMEOUT);
		CHECK_EQ(xhci_cmd_abort(&t.x), XHCI_ABORT_COMPLETED);
		CHECK_EQ(xhci_cmd_late_result(&t.x, &lr), 0);
		CHECK_EQ(lr.cc, 1); CHECK_EQ(lr.slot_id, 7);
		CHECK_EQ(t.r->cmd_pending_phys, 0);
		t.f->ca_mode = 0;
		CHECK_EQ(noop(&t, &comp), 0);
		/* a later abort must not end early on a cc 24 left over from that episode */
		t.f->stuck_n = 1; t.f->ca_delay_reads = 2;
		CHECK_EQ(noop(&t, &comp), XHCI_E_TIMEOUT);
		CHECK_EQ(xhci_cmd_abort(&t.x), 0);
		CHECK_EQ(t.f->crr, 0);
		t.f->ca_delay_reads = 0;
		CHECK_EQ(noop(&t, &comp), 0);
		CHECK_EQ(t.r->n_events, t.f->n_ev_posted);                  /* every posted event was consumed */
	}

	/* a stale first CRR read (0 although the ring is stuck): after the grace look CRR reads 1, so the normal abort
	 * path runs (wait for the stop, consume cc 25/24) instead of an idle restart */
	t.f->stuck_n = 1; t.f->crr_stale_reads = 1; t.f->ca_delay_reads = 3;
	CHECK_EQ(noop(&t, &comp), XHCI_E_TIMEOUT);
	unsigned rc0 = t.r->n_idle_recheck, ab0 = t.f->n_aborts;
	CHECK_EQ(xhci_cmd_abort(&t.x), 0);
	CHECK_EQ(t.r->n_idle_recheck, rc0 + 1);
	CHECK_EQ(t.f->n_aborts, ab0 + 1);                               /* the controller really stopped */
	CHECK_EQ(t.f->crr, 0);
	CHECK_EQ(t.r->n_events, t.f->n_ev_posted);
	t.f->ca_delay_reads = 0;
	CHECK_EQ(noop(&t, &comp), 0);

	/* the event was lost but the command ran: the ring is idle (CRR=0), no CA is written, no 5 s wait, ring usable */
	t.f->swallow_n = 1;
	CHECK_EQ(noop(&t, &comp), XHCI_E_TIMEOUT);
	unsigned idle = t.f->n_ca_idle; d0 = t.f->delay_calls; aborts = t.f->n_aborts;
	CHECK_EQ(xhci_cmd_abort(&t.x), 0);
	CHECK_EQ(t.f->n_ca_idle, idle + 1);                             /* CA was written to the idle controller and ignored */
	CHECK_EQ(t.f->n_aborts, aborts);
	CHECK(t.f->delay_calls - d0 >= 500 && t.f->delay_calls - d0 <= 1100);   /* only the short grace (20 ms), not 5 s */
	CHECK_EQ(t.r->n_idle_restarts, 1);
	CHECK_EQ(noop(&t, &comp), 0);
	teardown(&t);

	/* a controller that ignores CA (CRR stays 1): bounded, TIMEOUT, still wedged */
	setup(&t, 16, 16);
	t.f->stuck_n = 1; t.f->ca_mode = 3;
	CHECK_EQ(noop(&t, &comp), XHCI_E_TIMEOUT);
	d0 = t.f->delay_calls;
	CHECK_EQ(xhci_cmd_abort(&t.x), XHCI_E_TIMEOUT);
	CHECK(t.f->delay_calls - d0 >= 200000 && t.f->delay_calls - d0 <= 300000);
	CHECK(t.r->cmd_pending_phys != 0);
	CHECK_EQ(noop(&t, &comp), XHCI_E_BUSY);
	teardown(&t);

	/* a controller that never answers CA: bounded, TIMEOUT, still wedged */
	setup(&t, 16, 16);
	t.f->stuck_n = 1; t.f->ca_mode = 2;
	CHECK_EQ(noop(&t, &comp), XHCI_E_TIMEOUT);
	d0 = t.f->delay_calls;
	CHECK_EQ(xhci_cmd_abort(&t.x), XHCI_E_TIMEOUT);
	CHECK(t.f->delay_calls - d0 >= 200000 && t.f->delay_calls - d0 <= 300000);
	CHECK(t.r->cmd_pending_phys != 0);
	CHECK_EQ(noop(&t, &comp), XHCI_E_BUSY);
	teardown(&t);

	/* a controller that dies: dead before the abort (nothing written) and dying on CA (HSE while CRR=1) */
	setup(&t, 16, 16);
	t.f->stuck_n = 1;
	CHECK_EQ(noop(&t, &comp), XHCI_E_TIMEOUT);
	t.f->usbsts = 4; w0 = t.f->nlog; unsigned l1 = rf_printk_lines_get();
	CHECK_EQ(xhci_cmd_abort(&t.x), XHCI_E_DEAD);
	CHECK_EQ(t.f->nlog, w0);
	CHECK_EQ(rf_printk_lines_get() - l1, 1);                        /* one log line for the death */
	t.f->usbsts = 0; t.f->hse_on_ca = 1; d0 = t.f->delay_calls;
	CHECK_EQ(xhci_cmd_abort(&t.x), XHCI_E_DEAD);
	CHECK(t.f->delay_calls - d0 <= 2);                              /* ends on the first pass, not after 5 s */
	teardown(&t);
}

int main(void)
{
	printf("MOCK TEST xhci_ring (fake xHCI controller model, not hardware)\n");
	test_init();
	test_cmd_basic();
	test_cmd_ring_wrap();
	test_event_ring_wrap();
	test_bad_completion();
	test_timeout();
	test_bad_cycle();
	test_unexpected_events();
	test_ring_api();
	test_dead_controller();
	test_review_fixes();
	test_abort();
	printf("MOCK TEST result: %d checks passed, %d failed\n", pass_n, fail_n);
	return fail_n ? 1 : 0;
}
