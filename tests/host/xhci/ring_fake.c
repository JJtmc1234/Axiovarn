/* SPDX-License-Identifier: MIT */
/* MOCK: minimal xHCI controller model for the ring-layer tests. NOT hardware. Owner: L01-W06. */
#include "ring_fake.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nodump.h"      /* no core dumps, fatal signals exit 99 (Archie rule) */

/* ---- the controller ----------------------------------------------------------------------------- */
struct rf *rf_new(void)
{
	struct rf *f = calloc(1, sizeof *f);
	f->slot_override = -1; f->next_slot = 1; f->now_us = 1000;
	return f;
}
void rf_free(struct rf *f) { free(f); }

/* addresses the driver programs are BUS addresses (ax_phys_to_bus); the host pointer is bus - bus_off */
#define H(a) ((void *)(uintptr_t)((a) - rfmem.bus_off))

static void ev_load(struct rf *f)             /* learn the event ring from ERSTBA when it is first needed */
{
	if (f->ev || !f->erstba) return;
	const uint32_t *e = (const uint32_t *)rfmem_host(f->erstba, 16);
	if (!e) { f->n_bad_dma++; return; }
	uint64_t eb = ((uint64_t)e[1] << 32) | e[0];
	uint32_t en = e[2] & 0xFFFF;
	if (!rfmem_host(eb, (size_t)en * 16)) { f->n_bad_dma++; return; }
	f->ev_bus = eb;
	f->ev = (struct xhci_trb *)H(f->ev_bus);
	f->ev_n = en;
	f->prod = 0; f->pcs = 1;
}

int rf_post(struct rf *f, struct xhci_trb t)
{
	ev_load(f);
	if (!f->ev) return -1;
	uint32_t next = (f->prod + 1) % f->ev_n;
	uint64_t deq_idx = f->erdp ? ((f->erdp & ~0xFULL) - f->ev_bus) / 16 : 0;
	if (next == deq_idx) { f->n_ev_full++; return -1; }       /* never overwrite what the driver has not consumed */
	struct xhci_trb *p = &f->ev[f->prod];
	p->param_lo = t.param_lo; p->param_hi = t.param_hi; p->status = t.status;
	__sync_synchronize();
	p->control = (t.control & ~1u) | (uint32_t)f->pcs;
	f->prod = next;
	if (f->prod == 0) f->pcs ^= 1;
	f->n_ev_posted++;
	return 0;
}

void rf_release(struct rf *f)
{
	for (int i = 0; i < f->nheld; i++) rf_post(f, f->held[i]);
	f->nheld = 0;
}

static void complete(struct rf *f, uint64_t trb_addr, const struct xhci_trb *c)
{
	uint32_t type = XHCI_TRB_TYPE(c->control), slot = XHCI_TRB_SLOT(c->control);
	int cc = 1;
	if (f->script_cc_n > 0) { cc = f->script_cc; f->script_cc_n--; }
	if (type == XHCI_CMD_ENABLE_SLOT && cc == 1)
		slot = f->slot_override >= 0 ? (uint32_t)f->slot_override : f->next_slot++;
	struct xhci_trb e = { (uint32_t)trb_addr, (uint32_t)(trb_addr >> 32), (uint32_t)cc << 24,
			      XHCI_TRB_MK(XHCI_EV_CMD_COMPLETE, 0) | (slot << 24) };
	if (f->swallow_n > 0) { f->swallow_n--; return; }
	if (f->hold_n > 0 && f->nheld < 8) { f->hold_n--; f->held[f->nheld++] = e; return; }
	rf_post(f, e);
}

/* the controller stops the ring: CRR=0, then the events */
static void rf_stop(struct rf *f, uint32_t v)
{
	f->crr = 0; f->stuck = 0;
	uint64_t at = f->stuck_at;
	if (f->ca_mode >= 4) {                                    /* the command finished just as CA arrived: CA is ignored */
		f->n_ca_idle++;
		rf_post(f, (struct xhci_trb){ (uint32_t)at, (uint32_t)(at >> 32), 1u << 24, XHCI_TRB_MK(XHCI_EV_CMD_COMPLETE, 0) | (7u << 24) });
		if (f->ca_mode == 5)                                  /* ...and a cc 24 trails it */
			rf_post(f, (struct xhci_trb){ (uint32_t)at, (uint32_t)(at >> 32), 24u << 24, XHCI_TRB_MK(XHCI_EV_CMD_COMPLETE, 0) });
		return;
	}
	f->n_aborts++;
	if (f->ca_mode == 2) return;
	if ((v & 4u) && f->ca_mode == 0)
		rf_post(f, (struct xhci_trb){ (uint32_t)at, (uint32_t)(at >> 32), 25u << 24, XHCI_TRB_MK(XHCI_EV_CMD_COMPLETE, 0) });
	rf_post(f, (struct xhci_trb){ (uint32_t)at, (uint32_t)(at >> 32), 24u << 24, XHCI_TRB_MK(XHCI_EV_CMD_COMPLETE, 0) });
}

static void run_cmd_ring(struct rf *f)
{
	if (!f->cmd_armed) return;
	for (int guard = 0; guard < 4096; guard++) {
		volatile struct xhci_trb *t = (volatile struct xhci_trb *)rfmem_host(f->cdeq, 16);
		if (!t) { f->n_bad_dma++; return; }
		if ((int)(t->control & 1) != f->ccs) { f->n_cmd_stalls++; return; }   /* the controller sees no new TRB */
		uint32_t type = XHCI_TRB_TYPE(t->control);
		if (type == 0) f->n_zero_trb++;                    /* the controller ran a TRB nobody enqueued */
		if (type == XHCI_TRB_LINK) {
			f->n_links++;
			if (t->control & XHCI_TRB_LINK_TC) { f->ccs ^= 1; f->n_toggles++; }
			f->cdeq = ((uint64_t)t->param_hi << 32) | t->param_lo;
			continue;
		}
		struct xhci_trb c = { t->param_lo, t->param_hi, t->status, t->control };
		uint64_t addr = f->cdeq;
		if (f->stuck_n > 0) { f->stuck_n--; f->stuck = 1; f->stuck_at = addr; f->crr = 1; return; }   /* never completes */
		f->cdeq += 16;
		f->n_cmds++; f->last_cmd_type = type;
		complete(f, addr, &c);
	}
}

static void wlog(struct rf *f, uint32_t off, uint64_t v)
{
	if (f->nlog < RF_MAX_LOG) { f->log[f->nlog].off = off; f->log[f->nlog].val = v; f->nlog++; }
}

/* ---- register interface: struct ax_xhci_hw (ax/xhci_hw.h), the same hook W08's fake uses ---------------- */
#define OPOFF 0x20u
#define RTOFF 0x2000u
#define DBOFF 0x1000u

static uint64_t hw_read(void *ctx, uint32_t off, uint8_t width)
{
	struct rf *f = ctx;
	if (width != 4) f->n_bad_width++;
	if (off == OPOFF + 0x04) { f->n_usbsts_reads++; return f->usbsts; }
	if (off == OPOFF + 0x18 && f->crr_stale_reads > 0) { f->crr_stale_reads--; return (uint32_t)(f->crcr & ~0x7ULL); }
	if (off == OPOFF + 0x18) {
		if (f->ca_pending_reads > 0 && --f->ca_pending_reads == 0) rf_stop(f, (uint32_t)f->ca_pending_v);
		return (uint32_t)(f->crcr & ~0x7ULL) | (f->crr ? 8u : 0u);
	}
	if (off == OPOFF + 0x1C) return (uint32_t)(f->crcr >> 32);
	return 0;
}

static void hw_write(void *ctx, uint32_t off, uint8_t width, uint64_t val)
{
	struct rf *f = ctx;
	uint32_t v = (uint32_t)val;
	if (width != 4) f->n_bad_width++;
	wlog(f, off, v);
	if (off == RTOFF + 0x28) { f->erstsz = v; return; }
	if (off == OPOFF + 0x18 && (v & 6u)) {                    /* CS (bit 1) or CA (bit 2) */
		if (!f->crr) { f->n_ca_idle++; return; }              /* nothing running: ignored */
		if (f->hse_on_ca) { f->usbsts |= 5u; return; }
		if (f->ca_mode == 3) return;                          /* the controller ignores CA: CRR stays 1 */
		if (f->ca_delay_reads > 0) { f->ca_pending_reads = f->ca_delay_reads; f->ca_pending_v = (int)v; return; }
		rf_stop(f, v);
		return;
	}
	if ((off == OPOFF + 0x18 || off == OPOFF + 0x1C) && f->crr) { f->n_crcr_while_crr++; return; }   /* rule violation, write ignored */
	if (off == OPOFF + 0x18) { f->crcr = (f->crcr & ~0xFFFFFFFFULL) | v; return; }
	if (off == OPOFF + 0x1C) {
		f->crcr = (f->crcr & 0xFFFFFFFFULL) | ((uint64_t)v << 32);
		f->cdeq = f->crcr & ~0x3FULL; f->ccs = (int)(f->crcr & 1); f->cmd_armed = 1; return;
	}
	if (off == RTOFF + 0x30) { f->erstba = (f->erstba & ~0xFFFFFFFFULL) | v; return; }
	if (off == RTOFF + 0x34) { f->erstba = (f->erstba & 0xFFFFFFFFULL) | ((uint64_t)v << 32); return; }
	if (off == RTOFF + 0x38) {
		f->erdp = (f->erdp & ~0xFFFFFFFFULL) | v;
		f->n_erdp_writes++;
		if (f->ev && !(v & 8)) f->n_erdp_no_ehb++;
		return;
	}
	if (off == RTOFF + 0x3C) {
		f->erdp = (f->erdp & 0xFFFFFFFFULL) | ((uint64_t)v << 32);
		if (f->ev) {
			uint64_t p = f->erdp & ~0xFULL, b = f->ev_bus;
			if (p < b || p >= b + (uint64_t)f->ev_n * 16) f->n_erdp_outside++;
		}
		return;
	}
	if (off >= DBOFF && off < DBOFF + 4 * 256) {
		if (off == DBOFF && f->stuck) { f->n_db0++; f->db0_seen++; return; }   /* still busy: a doorbell changes nothing */
		if (off == DBOFF) {
			f->n_db0++; f->db0_seen++;
			if (f->hse_on_db0 && f->db0_seen == f->hse_on_db0) { f->usbsts |= 5u; return; }   /* dies: nothing processed */
			if (f->usbsts & 1u) f->n_cmd_stalls += 1000;      /* a doorbell while halted: counted as a rule violation */
			else run_cmd_ring(f);
		} else f->n_db_other++;
		return;
	}
}

static void hw_delay(void *ctx, uint32_t us)
{
	struct rf *f = ctx;
	f->delay_calls++; f->now_us += us;
}

static uint64_t hw_now(void *ctx) { return ((struct rf *)ctx)->now_us; }

void rf_attach(struct rf *f, struct ax_xhci *x)
{
	memset(x, 0, sizeof *x);
	f->hw.read = hw_read; f->hw.write = hw_write; f->hw.delay_us = hw_delay; f->hw.now_us = hw_now; f->hw.ctx = f;
	x->hw = &f->hw;
	x->op_off = OPOFF; x->rt_off = RTOFF; x->db_off = DBOFF;
	x->max_slots = 8; x->max_slots_en = 8; x->max_ports = 255; x->ac64 = true;
	x->mmio_len = 0x10000;
}

