/* SPDX-License-Identifier: GPL-3.0-only */
/* xhci_ring.c - xHCI command ring, event ring and transfer rings (T031 slice B, L01-W06).
 * See xhci_ring.h for the contract. Every loop here has a hard bound; polling only. */
#include <ax/types.h>
#include <ax/dma.h>
#include <ax/heap.h>
#include <ax/barrier.h>
#include <ax/printk.h>
#include <ax/string.h>
#include "xhci_core.h"
#include "xhci_ring.h"

#define OP_CRCR        0x18u
#define IR0            0x20u            /* interrupter 0 register set, relative to the runtime base */
#define IR_ERSTSZ      (IR0 + 0x08u)
#define IR_ERSTBA      (IR0 + 0x10u)
#define IR_ERDP        (IR0 + 0x18u)
#define CRCR_RCS       (1u << 0)
#define CRCR_CA        (1u << 2)
#define CRCR_CRR       (1u << 3)
#define ABORT_IDLE_GRACE_US 20000u      /* idle ring: how long to look for a completion that CA may release, or a cc 24 */
#define ABORT_TIMEOUT_US 5000000u       /* CRR must clear within about 5 s, else only a controller reset helps */
#define ERDP_EHB       (1u << 3)
#define RING_MIN_TRBS  16u
#define RING_MAX_TRBS  256u             /* one 4 KiB segment: aligned, so it cannot cross 64 KiB */
#define POLL_STEP_US   20u
#define POLL_MAX_ITERS 3100000u         /* hard cap, above the longest accepted timeout (60 s = 3 000 000 steps of 20 us) */
#define CMD_TIMEOUT_US 5000000u
#define LOG_LIMIT      8u               /* oddities logged per kind, after that only counted */

struct xhci_ring {
	struct xhci_trb *trbs;
	u64 phys;       /* BUS address of TRB 0 (what the controller sees) */
	u32 n;          /* TRBs including the Link TRB at n-1 */
	u32 enq;        /* index of the next TRB to write, always < n-1 */
	u32 used;       /* TRBs written since the last reclaim */
	u8  pcs;        /* producer cycle state for the next TRB */
};

/* ---- small helpers ------------------------------------------------------------------------ */
static inline u32 vrd32(const volatile u32 *p) { return *p; }
static inline void vwr32(volatile u32 *p, u32 v) { *p = v; }

static u32 dma_flags(const struct ax_xhci *x)
{
	return x->ac64 ? 0u : AX_DMA_32BIT;
}

/* Allocate zeroed 64-byte aligned memory that does not cross a 64 KiB boundary (xHCI 4.9, 6.5). *bus receives the
 * address the CONTROLLER must use (ax_phys_to_bus of the physical address, identity today, different behind an
 * IOMMU); everything this file programs into a register, a Link TRB, an ERST entry or compares with an event
 * pointer is such a bus address. The CPU keeps using the virtual pointer. */
static void *ring_mem(const struct ax_xhci *x, size_t size, u64 *bus)
{
	uint64_t p = 0;                                 /* the DMA API uses uint64_t (unsigned long), u64 is long long */
	void *v = ax_dma_alloc_flags(size, 64, dma_flags(x), &p);
	if (!v)
		return NULL;
	uint64_t b = ax_phys_to_bus(p);
	if ((p & 63u) || (b & 63u) || ((b & 0xFFFFu) + size) > 0x10000u) {
		printk("xhci: ring memory at bus 0x%llx size %zu violates the alignment/64K rule\n",
		       (unsigned long long)b, size);
		ax_dma_free(v, size);
		return NULL;
	}
	*bus = b;
	return v;
}

const char *xhci_cc_name(u32 cc)
{
	switch (cc) {
	case 1: return "success";
	case 2: return "data buffer error";
	case 3: return "babble detected";
	case 4: return "USB transaction error";
	case 5: return "TRB error";
	case 6: return "stall";
	case 7: return "resource error";
	case 8: return "bandwidth error";
	case 9: return "no slots available";
	case 10: return "invalid stream type";
	case 11: return "slot not enabled";
	case 12: return "endpoint not enabled";
	case 13: return "short packet";
	case 14: return "ring underrun";
	case 15: return "ring overrun";
	case 17: return "parameter error";
	case 19: return "context state error";
	case 21: return "event ring full";
	case 24: return "command ring stopped";
	case 25: return "command aborted";
	case 26: return "stopped";
	default: return "unknown";
	}
}

int xhci_cc_to_err(u32 cc)
{
	if (cc == XHCI_CC_SUCCESS)
		return 0;
	return cc == XHCI_CC_NO_SLOTS ? XHCI_E_NOSLOTS : XHCI_E_CC;
}

/* ---- producer ring ------------------------------------------------------------------------- */
struct xhci_ring *xhci_ring_new(struct ax_xhci *x, u32 ntrbs)
{
	if (!x || ntrbs < RING_MIN_TRBS || ntrbs > RING_MAX_TRBS)
		return NULL;
	struct xhci_ring *r = ax_kzalloc(sizeof *r);
	if (!r)
		return NULL;
	size_t size = (size_t)ntrbs * XHCI_TRB_SIZE;
	r->trbs = ring_mem(x, size, &r->phys);
	if (!r->trbs) {
		ax_kfree(r);
		return NULL;
	}
	r->n = ntrbs;
	r->enq = 0;
	r->pcs = 1;
	r->used = 0;
	struct xhci_trb *lk = &r->trbs[ntrbs - 1];       /* Link TRB back to TRB 0, Toggle Cycle */
	lk->param_lo = (u32)r->phys;
	lk->param_hi = (u32)(r->phys >> 32);
	lk->status = 0;
	lk->control = XHCI_TRB_MK(XHCI_TRB_LINK, XHCI_TRB_LINK_TC);   /* cycle bit set when the producer gets there */
	return r;
}

void xhci_ring_free(struct ax_xhci *x, struct xhci_ring *r)
{
	(void)x;
	if (!r)
		return;
	ax_dma_free(r->trbs, (size_t)r->n * XHCI_TRB_SIZE);
	ax_kfree(r);
}

u64 xhci_ring_phys(const struct xhci_ring *r) { return r ? r->phys : 0; }
u64 xhci_ring_enq_phys(const struct xhci_ring *r) { return r ? r->phys + (u64)r->enq * XHCI_TRB_SIZE : 0; }
u8 xhci_ring_cycle(const struct xhci_ring *r) { return r ? r->pcs : 0; }
u32 xhci_ring_free_trbs(const struct xhci_ring *r) { return r ? (r->n - 1) - r->used : 0; }
void xhci_ring_reclaim(struct xhci_ring *r) { if (r) r->used = 0; }

int xhci_ring_enqueue(struct xhci_ring *r, u64 param, u32 status, u32 control, u64 *trb_phys)
{
	if (!r)
		return XHCI_E_BADARG;
	u32 type = XHCI_TRB_TYPE(control);
	if (type == XHCI_TRB_LINK || type == 0 || type >= XHCI_EV_TRANSFER)
		return XHCI_E_BADARG;
	if (r->used >= r->n - 1)
		return XHCI_E_FULL;

	struct xhci_trb *t = &r->trbs[r->enq];
	vwr32(&t->param_lo, (u32)param);
	vwr32(&t->param_hi, (u32)(param >> 32));
	vwr32(&t->status, status);
	ax_wmb();                                   /* the controller must not see the cycle bit before the body */
	vwr32(&t->control, (control & ~XHCI_TRB_CYCLE) | (r->pcs ? XHCI_TRB_CYCLE : 0u));
	if (trb_phys)
		*trb_phys = r->phys + (u64)r->enq * XHCI_TRB_SIZE;
	r->used++;
	r->enq++;

	if (r->enq == r->n - 1) {                   /* next slot is the Link TRB: publish it and toggle */
		struct xhci_trb *lk = &r->trbs[r->n - 1];
		ax_wmb();
		vwr32(&lk->control, XHCI_TRB_MK(XHCI_TRB_LINK, XHCI_TRB_LINK_TC) | (r->pcs ? XHCI_TRB_CYCLE : 0u));
		r->enq = 0;
		r->pcs ^= 1u;
	}
	return 0;
}

/* CRCR holds the ring pointer in bits 63:6, so a restart address must be 64-byte aligned while TRBs are 16 bytes.
 * Move the enqueue pointer forward to the next 64-byte boundary (skipping the TRBs in between: the controller
 * restarts exactly there and never reads them); if that reaches the Link TRB, take the normal wrap (publish the
 * Link, toggle the cycle) and use TRB 0, which is aligned because the ring base is.
 * Each skipped slot gets a No-Op TRB with the current cycle: a slot left zero would carry cycle 0, which equals the
 * producer cycle of the NEXT lap, and the controller would run it as a command of type 0 when it gets there. */
static void ring_align_enq(struct xhci_ring *r)
{
	while ((r->enq & 3u) != 0) {
		struct xhci_trb *t = &r->trbs[r->enq];
		vwr32(&t->param_lo, 0);
		vwr32(&t->param_hi, 0);
		vwr32(&t->status, 0);
		ax_wmb();
		vwr32(&t->control, XHCI_TRB_MK(XHCI_CMD_NOOP, 0) | (r->pcs ? XHCI_TRB_CYCLE : 0u));
		r->enq++;
		if (r->enq == r->n - 1) {
			struct xhci_trb *lk = &r->trbs[r->n - 1];
			ax_wmb();
			vwr32(&lk->control, XHCI_TRB_MK(XHCI_TRB_LINK, XHCI_TRB_LINK_TC) | (r->pcs ? XHCI_TRB_CYCLE : 0u));
			r->enq = 0;
			r->pcs ^= 1u;
		}
	}
}

/* ---- rings init / fini ---------------------------------------------------------------------- */
int xhci_rings_init(struct ax_xhci *x, u32 cmd_trbs, u32 ev_trbs)
{
	if (!x || cmd_trbs < RING_MIN_TRBS || cmd_trbs > RING_MAX_TRBS ||
	    ev_trbs < RING_MIN_TRBS || ev_trbs > RING_MAX_TRBS) {
		printk("xhci: rings_init: bad arguments\n");
		return XHCI_E_BADARG;
	}
	if (x->rings) {
		printk("xhci: rings_init: rings already initialised\n");
		return XHCI_E_BADARG;
	}
	if (xhci_rd32(x, x->op_off + OP_CRCR) & CRCR_CRR) {
		printk("xhci: rings_init: command ring is running (CRR=1), controller not halted\n");
		return XHCI_E_BUSY;
	}
	struct xhci_rings *r = ax_kzalloc(sizeof *r);
	if (!r) {
		printk("xhci: rings_init: out of memory\n");
		return XHCI_E_NOMEM;
	}
	x->rings = r;
	r->cmd_timeout_us = CMD_TIMEOUT_US;
	r->cmd = xhci_ring_new(x, cmd_trbs);
	r->ev = ring_mem(x, (size_t)ev_trbs * XHCI_TRB_SIZE, &r->ev_phys);
	r->erst = ring_mem(x, 64, &r->erst_phys);
	if (!r->cmd || !r->ev || !r->erst) {
		printk("xhci: rings_init: out of DMA memory\n");
		r->ev_n = ev_trbs;
		xhci_rings_free(x);
		return XHCI_E_NOMEM;
	}
	r->ev_n = ev_trbs;
	r->ev_deq = 0;
	r->ev_ccs = 1;
	r->erst[0].param_lo = (u32)r->ev_phys;       /* ERST entry: segment base, size in TRBs */
	r->erst[0].param_hi = (u32)(r->ev_phys >> 32);
	r->erst[0].status = ev_trbs;
	r->erst[0].control = 0;
	ax_wmb();

	xhci_wr64(x, x->op_off + OP_CRCR, xhci_ring_phys(r->cmd) | CRCR_RCS);
	xhci_wr32(x, x->rt_off + IR_ERSTSZ, 1);
	xhci_wr64(x, x->rt_off + IR_ERDP, r->ev_phys);
	xhci_wr64(x, x->rt_off + IR_ERSTBA, r->erst_phys);     /* last: this arms the event ring */
	return 0;
}

void xhci_rings_free(struct ax_xhci *x)
{
	if (!x || !x->rings)
		return;
	struct xhci_rings *r = XHCI_RINGS(x);
	if (xhci_rd32(x, x->op_off + XHCI_OP_USBSTS) & XHCI_STS_HCH) {
		/* halted: stop the controller pointing at memory we are about to free */
		xhci_wr64(x, x->op_off + OP_CRCR, 0);
		xhci_wr32(x, x->rt_off + IR_ERSTSZ, 0);
		xhci_wr64(x, x->rt_off + IR_ERDP, 0);
		xhci_wr64(x, x->rt_off + IR_ERSTBA, 0);
	}
	xhci_ring_free(x, r->cmd);
	if (r->ev)
		ax_dma_free(r->ev, (size_t)r->ev_n * XHCI_TRB_SIZE);
	if (r->erst)
		ax_dma_free(r->erst, 64);
	ax_kfree(r);
	x->rings = NULL;
}

/* ---- event ring ------------------------------------------------------------------------------- */
int xhci_event_next(struct ax_xhci *x, struct xhci_trb *ev)
{
	struct xhci_rings *r = XHCI_RINGS(x);
	if (!r || !r->ev || !ev)
		return 0;
	struct xhci_trb *t = &r->ev[r->ev_deq];
	u32 ctl = vrd32(&t->control);
	if ((ctl & XHCI_TRB_CYCLE) != r->ev_ccs)
		return 0;                              /* not ours yet (or a wrong-cycle TRB): leave everything alone */
	ax_rmb();                                      /* read the body only after seeing the cycle bit */
	ev->param_lo = vrd32(&t->param_lo);
	ev->param_hi = vrd32(&t->param_hi);
	ev->status = vrd32(&t->status);
	ev->control = ctl;
	r->ev_deq++;
	if (r->ev_deq == r->ev_n) {
		r->ev_deq = 0;
		r->ev_ccs ^= 1u;
	}
	r->n_events++;
	/* tell the controller how far we got; EHB=1 clears Event Handler Busy */
	xhci_wr64(x, x->rt_off + IR_ERDP, (r->ev_phys + (u64)r->ev_deq * XHCI_TRB_SIZE) | ERDP_EHB);
	return 1;
}

static void stash_push(struct xhci_rings *r, const struct xhci_trb *ev)
{
	if (r->xfer_count >= XHCI_STASH_XFER) {
		r->n_stash_drop++;
		if (r->n_stash_drop <= LOG_LIMIT)
			printk("xhci: transfer event stash full, event dropped\n");
		return;
	}
	r->xfer_stash[(r->xfer_head + r->xfer_count) % XHCI_STASH_XFER] = *ev;
	r->xfer_count++;
}

/* Is p a plausible TRB address inside the command ring? */
static bool cmd_ptr_ok(const struct xhci_rings *r, u64 p)
{
	if (!r->cmd || (p & 15u))
		return false;
	u64 base = r->cmd->phys;
	return p >= base && p < base + (u64)(r->cmd->n - 1) * XHCI_TRB_SIZE;   /* the Link TRB never completes */
}

u32 xhci_event_route(struct ax_xhci *x, const struct xhci_trb *ev)
{
	struct xhci_rings *r = XHCI_RINGS(x);
	if (!r || !ev)
		return 0;
	u32 type = XHCI_TRB_TYPE(ev->control);
	switch (type) {
	case XHCI_EV_PORT_STATUS: {
		u32 port = (ev->param_lo >> 24) & 0xFFu;
		if (port == 0 || port > x->max_ports) {          /* a port the controller does not have */
			r->n_unexpected++;
			break;
		}
		r->port_bitmap[port / 8] |= (u8)(1u << (port % 8));
		if (r->port_cb)
			r->port_cb(r->port_ctx, (u8)port);
		break;
	}
	case XHCI_EV_TRANSFER: {
		u32 slot = XHCI_TRB_SLOT(ev->control);
		if (slot == 0 || slot > x->max_slots_en) {
			if (++r->n_bad_slot <= LOG_LIMIT)
				printk("xhci: transfer event with slot id %u out of range, dropped\n", slot);
			break;
		}
		stash_push(r, ev);
		break;
	}
	case XHCI_EV_CMD_COMPLETE: {
		u64 p = ((u64)ev->param_hi << 32) | ev->param_lo;
		if (r->cmd_pending_phys && p == r->cmd_pending_phys) {
			r->cmd_pending_phys = 0;               /* late completion of a timed-out command */
			r->n_stale_cmd++;
		} else if (!cmd_ptr_ok(r, p)) {
			if (++r->n_bad_ptr <= LOG_LIMIT)
				printk("xhci: command completion pointer 0x%llx is not in the command ring, ignored\n",
				       (unsigned long long)p);
		} else {
			r->n_stale_cmd++;                      /* a real TRB address, but not the command we wait for */
		}
		break;
	}
	default:
		if (++r->n_unknown_type <= LOG_LIMIT)
			printk("xhci: ignoring event type %u (cc %u)\n", type, XHCI_TRB_CC(ev->status));
		break;
	}
	return type;
}

int xhci_events_drain(struct ax_xhci *x)
{
	struct xhci_rings *r = XHCI_RINGS(x);
	struct xhci_trb ev;
	int n = 0;
	if (!r)
		return 0;
	while ((u32)n < r->ev_n && xhci_event_next(x, &ev)) {
		xhci_event_route(x, &ev);
		n++;
	}
	return n;
}

void xhci_set_port_cb(struct ax_xhci *x, void (*cb)(void *ctx, u8 port_id), void *ctx)
{
	struct xhci_rings *r = XHCI_RINGS(x);
	if (!r)
		return;
	r->port_cb = cb;
	r->port_ctx = ctx;
}

int xhci_port_events_take(struct ax_xhci *x, u8 *out, int max)
{
	struct xhci_rings *r = XHCI_RINGS(x);
	int n = 0;
	if (!r || !out || max <= 0)
		return 0;
	for (u32 port = 1; port < 256 && n < max; port++) {
		u8 bit = (u8)(1u << (port % 8));
		if (r->port_bitmap[port / 8] & bit) {
			r->port_bitmap[port / 8] &= (u8)~bit;
			out[n++] = (u8)port;
		}
	}
	return n;
}

/* ---- controller health ------------------------------------------------------------------------ */
static bool sts_dead(u32 s)
{
	return (s & (XHCI_STS_HCH | XHCI_STS_HSE)) != 0;   /* all ones has HCH set too: a gone device reads as dead */
}

int xhci_ctrl_check(struct ax_xhci *x, const char *before)
{
	struct xhci_rings *r = x ? XHCI_RINGS(x) : NULL;
	if (!x)
		return XHCI_E_BADARG;
	u32 s = xhci_rd32(x, x->op_off + XHCI_OP_USBSTS);
	if (!sts_dead(s)) {
		if (r)
			r->dead_logged = false;              /* alive again: a later death is news */
		return 0;
	}
	if (r && !r->dead_logged) {
		r->dead_logged = true;
		printk("xhci: controller %s (USBSTS=0x%x) before %s, no doorbell rung\n",
		       (s == 0xFFFFFFFFu) ? "is gone" : (s & XHCI_STS_HSE) ? "reported a host system error" : "is halted",
		       s, before ? before : "a doorbell");
	}
	return XHCI_E_DEAD;
}

/* ---- polling core ------------------------------------------------------------------------------ */
typedef bool (*match_fn)(struct ax_xhci *x, const struct xhci_trb *ev, void *arg);

/* Read events until match() accepts one (returned in *out) or the timeout runs out. Non-matching events are
 * routed (stashed, counted, port bitmap). Time advances only through xhci_delay_us. Returns 1 on a match, 0 on
 * timeout, XHCI_E_DEAD if USBSTS shows the controller died (checked once per empty pass, quietly). */
static int poll_for(struct ax_xhci *x, u32 timeout_us, match_fn match, void *arg, struct xhci_trb *out)
{
	struct xhci_rings *r = XHCI_RINGS(x);
	u32 iters = timeout_us / POLL_STEP_US + 1;
	if (iters > POLL_MAX_ITERS)
		iters = POLL_MAX_ITERS;
	for (u32 i = 0; i < iters; i++) {
		struct xhci_trb ev;
		u32 budget = r->ev_n;                  /* never more than one ring's worth per pass */
		while (budget-- && xhci_event_next(x, &ev)) {
			if (match(x, &ev, arg)) {
				*out = ev;
				return 1;
			}
			xhci_event_route(x, &ev);
		}
		if (sts_dead(xhci_rd32(x, x->op_off + XHCI_OP_USBSTS)))
			return XHCI_E_DEAD;
		xhci_delay_us(x, POLL_STEP_US);
	}
	return 0;
}

/* ---- commands ----------------------------------------------------------------------------------- */
static bool match_cmd(struct ax_xhci *x, const struct xhci_trb *ev, void *arg)
{
	(void)x;
	u64 want = *(const u64 *)arg;
	return XHCI_TRB_TYPE(ev->control) == XHCI_EV_CMD_COMPLETE &&
	       (((u64)ev->param_hi << 32) | ev->param_lo) == want;
}

int xhci_cmd(struct ax_xhci *x, const struct xhci_trb *in, struct xhci_trb *completion)
{
	struct xhci_rings *r = x ? XHCI_RINGS(x) : NULL;
	if (!r || !r->cmd || !in)
		return XHCI_E_BADARG;
	u32 type = XHCI_TRB_TYPE(in->control);
	if (type < XHCI_CMD_ENABLE_SLOT || type > XHCI_CMD_NOOP)
		return XHCI_E_BADARG;

	struct xhci_trb ev;
	if (xhci_ctrl_check(x, "ringing the command doorbell"))
		return XHCI_E_DEAD;                    /* nothing enqueued, doorbell untouched */
	if (r->cmd_pending_phys) {
		/* An earlier command timed out and the ring is wedged (no CRCR.CA abort in stage 1: the controller must
		 * be reset and the rings re-created, W05's call). Give a late completion ONE look (no waiting), then fail
		 * at once: N ports must not cost N x timeout. */
		int pr = poll_for(x, 0, match_cmd, &r->cmd_pending_phys, &ev);
		if (pr == XHCI_E_DEAD) {
			xhci_ctrl_check(x, "checking an earlier command");   /* logs once */
			return XHCI_E_DEAD;
		}
		if (pr == 0) {
			if (!r->busy_logged) {
				r->busy_logged = true;
				printk("xhci: command ring wedged by a command that never completed, reset the controller\n");
			}
			return XHCI_E_BUSY;
		}
		r->cmd_pending_phys = 0;
		r->n_stale_cmd++;
	}
	xhci_ring_reclaim(r->cmd);                     /* synchronous: everything before is consumed */

	u64 trb_phys = 0;
	int rc = xhci_ring_enqueue(r->cmd, ((u64)in->param_hi << 32) | in->param_lo, in->status, in->control, &trb_phys);
	if (rc)
		return rc;
	r->cmd_pending_phys = trb_phys;
	ax_wmb();
	xhci_ring_doorbell(x, 0, 0);

	int pr = poll_for(x, r->cmd_timeout_us, match_cmd, &trb_phys, &ev);
	if (pr == XHCI_E_DEAD) {
		xhci_ctrl_check(x, "waiting for a command completion");   /* logs once */
		return XHCI_E_DEAD;
	}
	if (pr == 0) {
		r->n_timeouts++;
		printk("xhci: command type %u timed out\n", type);
		return XHCI_E_TIMEOUT;
	}
	r->cmd_pending_phys = 0;
	if (completion)
		*completion = ev;
	u32 cc = XHCI_TRB_CC(ev.status);
	int err = xhci_cc_to_err(cc);
	if (err) {
		r->n_cmd_fail++;
		printk("xhci: command type %u failed: completion code %u (%s)\n", type, cc, xhci_cc_name(cc));
		return err;
	}
	if (type == XHCI_CMD_ENABLE_SLOT) {
		u32 slot = XHCI_TRB_SLOT(ev.control);
		if (slot == 0 || slot > x->max_slots_en) {
			r->n_cmd_fail++;
			printk("xhci: Enable Slot returned slot id %u, valid range is 1..%u\n", slot, x->max_slots_en);
			return XHCI_E_PROTO;
		}
	}
	r->n_cmd_ok++;
	return 0;
}

/* Wait for the end of an abort: the Command Ring Stopped event (cc 24), or the real completion of the pending command
 * if it won the race against CA. The cc 25 event of the aborted command does not end the wait: it is routed as a late
 * completion and cc 24 follows. cc 24 is NOT matched by TRB pointer: which TRB the Stopped event points at (the
 * stopped one or the next) is not something this code can rely on (unverified), and no command is in flight to
 * confuse it with, because the ring is stopped and the next one is only enqueued after this returns. */
static bool match_abort(struct ax_xhci *x, const struct xhci_trb *ev, void *arg)
{
	(void)x;
	if (XHCI_TRB_TYPE(ev->control) != XHCI_EV_CMD_COMPLETE)
		return false;
	u32 cc = XHCI_TRB_CC(ev->status);
	if (cc == XHCI_CC_CMD_RING_STOPPED)
		return true;
	return cc != XHCI_CC_CMD_ABORTED && (((u64)ev->param_hi << 32) | ev->param_lo) == *(const u64 *)arg;
}

static void save_late(struct xhci_rings *r, const struct xhci_trb *ev)
{
	r->late.cc = (u8)XHCI_TRB_CC(ev->status);
	r->late.slot_id = (u8)XHCI_TRB_SLOT(ev->control);
	r->late.param_lo = ev->param_lo;
	r->late.param_hi = ev->param_hi;
	r->late_valid = true;
}

/* Restart the stopped (or idle) command ring: every older TRB is dropped; the next command is the first thing the
 * controller sees. CRCR holds the pointer in bits 63:6, so the restart address is moved to a 64-byte boundary. */
static void cmd_ring_restart(struct ax_xhci *x, struct xhci_rings *r)
{
	r->cmd_pending_phys = 0;
	r->busy_logged = false;
	xhci_ring_reclaim(r->cmd);
	ring_align_enq(r->cmd);
	xhci_wr64(x, x->op_off + OP_CRCR, xhci_ring_enq_phys(r->cmd) | (xhci_ring_cycle(r->cmd) ? CRCR_RCS : 0));
}

int xhci_cmd_late_result(struct ax_xhci *x, struct xhci_cmd_result *res)
{
	struct xhci_rings *r = x ? XHCI_RINGS(x) : NULL;
	if (!r || !res || !r->late_valid)
		return XHCI_E_BADARG;
	*res = r->late;
	return 0;
}

int xhci_cmd_abort(struct ax_xhci *x)
{
	struct xhci_rings *r = x ? XHCI_RINGS(x) : NULL;
	if (!r || !r->cmd)
		return XHCI_E_BADARG;
	r->late_valid = false;
	if (!r->cmd_pending_phys)
		return 0;                              /* nothing outstanding */

	struct xhci_trb ev;
	/* the completion may have arrived since the timeout: one look, no waiting (a dead controller ends it with
	 * XHCI_E_DEAD before anything is written). Every other event queued up is routed here, so a stale cc 24 from an
	 * earlier episode cannot end the wait below. */
	int pr = poll_for(x, 0, match_cmd, &r->cmd_pending_phys, &ev);
	if (pr == XHCI_E_DEAD) {
		xhci_ctrl_check(x, "aborting a command");
		return XHCI_E_DEAD;
	}
	if (pr > 0) {
		save_late(r, &ev);
		r->n_late_completed++;
		cmd_ring_restart(x, r);                /* it completed: the ring is idle and fine, only the id is news */
		return XHCI_ABORT_COMPLETED;
	}

	u32 lo = xhci_rd32(x, x->op_off + OP_CRCR);
	if (lo == 0xFFFFFFFFu || sts_dead(xhci_rd32(x, x->op_off + XHCI_OP_USBSTS))) {
		xhci_ctrl_check(x, "aborting a command");
		return XHCI_E_DEAD;
	}
	/* CRR=0 means the controller is idle: the command ran and only its completion was lost (or is still being
	 * posted), or it was never fetched. There is nothing to wait 5 s for. CA is still written (an idle controller
	 * ignores it, unverified) because a completion held back by the controller may be released by it; then only a
	 * short grace period is spent looking for that completion or a cc 24, and the ring is restarted. */
	bool idle = !(lo & CRCR_CRR);

	/* xHCI 4.6.1.2: CRCR.CA, wait for CRR=0, then the events. Only the low dword is written, with CA alone: the
	 * pointer and RCS part is ignored while the ring runs and is re-written below. */
	xhci_wr32(x, x->op_off + OP_CRCR, CRCR_CA);
	for (;;) {
		bool stopped = idle;
		for (u32 t = 0, i = 0; !idle && i < POLL_MAX_ITERS && t <= ABORT_TIMEOUT_US; i++, t += POLL_STEP_US) {
			lo = xhci_rd32(x, x->op_off + OP_CRCR);
			if (lo == 0xFFFFFFFFu || sts_dead(xhci_rd32(x, x->op_off + XHCI_OP_USBSTS))) {
				xhci_ctrl_check(x, "waiting for the command ring to stop");
				return XHCI_E_DEAD;
			}
			if (!(lo & CRCR_CRR)) {
				stopped = true;
				break;
			}
			xhci_delay_us(x, POLL_STEP_US);
		}
		if (!stopped) {
			printk("xhci: command ring did not stop after CRCR.CA, reset the controller\n");
			return XHCI_E_TIMEOUT;         /* still wedged */
		}
		pr = poll_for(x, idle ? ABORT_IDLE_GRACE_US : ABORT_TIMEOUT_US, match_abort, &r->cmd_pending_phys, &ev);
		if (pr == XHCI_E_DEAD) {
			xhci_ctrl_check(x, "waiting for the command ring to stop");   /* logs once */
			return XHCI_E_DEAD;
		}
		if (pr == 0 && idle) {
			/* Nothing came. Look at CRR once more: if it is 1 now the controller was running after all (the
			 * first CRR=0 was a stale or early read), so take the normal abort path instead of restarting a
			 * ring the controller is still using. CA was already written. */
			lo = xhci_rd32(x, x->op_off + OP_CRCR);
			if (lo & CRCR_CRR && lo != 0xFFFFFFFFu) {
				idle = false;
				r->n_idle_recheck++;
				continue;
			}
			r->n_idle_restarts++;          /* the completion was lost for good */
			cmd_ring_restart(x, r);
			return 0;
		}
		if (pr == 0) {
			printk("xhci: no Command Ring Stopped event after CRCR.CA, reset the controller\n");
			return XHCI_E_TIMEOUT;
		}
		break;
	}
	int rc = 0;
	if (XHCI_TRB_CC(ev.status) != XHCI_CC_CMD_RING_STOPPED) {
		/* The command completed before CA took effect: report it, and take a cc 24 that may already be queued
		 * behind it, so it cannot end a later abort early. */
		save_late(r, &ev);
		r->n_late_completed++;
		rc = XHCI_ABORT_COMPLETED;
		struct xhci_trb st;
		u64 none = 0;
		(void)poll_for(x, 0, match_abort, &none, &st);
	} else {
		r->n_aborts++;
	}
	cmd_ring_restart(x, r);
	return rc;
}

int xhci_cmd_submit(struct ax_xhci *x, u64 param, u32 status, u32 control,
		    struct xhci_cmd_result *res, u32 timeout_ms)
{
	struct xhci_rings *r = x ? XHCI_RINGS(x) : NULL;
	if (!r)
		return XHCI_E_BADARG;
	struct xhci_trb in = { (u32)param, (u32)(param >> 32), status, control }, ev = {0, 0, 0, 0};
	u32 saved = r->cmd_timeout_us;
	if (timeout_ms)
		r->cmd_timeout_us = timeout_ms > 60000u ? 60000u * 1000u : timeout_ms * 1000u;
	int rc = xhci_cmd(x, &in, &ev);
	r->cmd_timeout_us = saved;
	if (res) {
		res->cc = (u8)XHCI_TRB_CC(ev.status);
		res->slot_id = (u8)XHCI_TRB_SLOT(ev.control);
		res->param_lo = ev.param_lo;
		res->param_hi = ev.param_hi;
	}
	return rc;
}

/* ---- transfer events ----------------------------------------------------------------------------- */
struct xfer_key { u8 slot, dci; };

static bool match_xfer(struct ax_xhci *x, const struct xhci_trb *ev, void *arg)
{
	(void)x;
	const struct xfer_key *k = arg;
	return XHCI_TRB_TYPE(ev->control) == XHCI_EV_TRANSFER && XHCI_TRB_SLOT(ev->control) == k->slot &&
	       XHCI_TRB_EP(ev->control) == k->dci;
}

static void fill_xfer(struct xhci_xfer_result *res, const struct xhci_trb *ev)
{
	if (!res)
		return;
	res->cc = (u8)XHCI_TRB_CC(ev->status);
	res->slot = (u8)XHCI_TRB_SLOT(ev->control);
	res->dci = (u8)XHCI_TRB_EP(ev->control);
	res->residual = XHCI_TRB_RESID(ev->status);
	res->trb_phys = ((u64)ev->param_hi << 32) | ev->param_lo;
}

int xhci_xfer_wait(struct ax_xhci *x, u8 slot, u8 dci, struct xhci_xfer_result *res, u32 timeout_ms)
{
	struct xhci_rings *r = x ? XHCI_RINGS(x) : NULL;
	if (!r || slot == 0 || slot > x->max_slots_en || dci == 0 || dci > 31)
		return XHCI_E_BADARG;
	struct xfer_key k = { slot, dci };
	for (u32 i = 0; i < r->xfer_count; i++) {      /* an earlier wait may have stashed it */
		u32 idx = (r->xfer_head + i) % XHCI_STASH_XFER;
		if (match_xfer(x, &r->xfer_stash[idx], &k)) {
			fill_xfer(res, &r->xfer_stash[idx]);
			for (u32 j = i; j + 1 < r->xfer_count; j++)
				r->xfer_stash[(r->xfer_head + j) % XHCI_STASH_XFER] =
					r->xfer_stash[(r->xfer_head + j + 1) % XHCI_STASH_XFER];
			r->xfer_count--;
			return 0;
		}
	}
	struct xhci_trb ev;
	u32 us = timeout_ms > 60000u ? 60000u * 1000u : timeout_ms * 1000u;
	int pr = poll_for(x, us, match_xfer, &k, &ev);       /* a dead controller ends the wait on the first empty pass */
	if (pr == XHCI_E_DEAD) {
		xhci_ctrl_check(x, "waiting for a transfer event");        /* logs once */
		return XHCI_E_DEAD;
	}
	if (pr == 0) {
		r->n_timeouts++;
		return XHCI_E_TIMEOUT;
	}
	fill_xfer(res, &ev);
	return 0;
}
