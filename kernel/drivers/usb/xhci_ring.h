/* SPDX-License-Identifier: GPL-3.0-only */
/* xhci_ring.h - xHCI command ring, event ring, transfer rings (T031 slice B, L01-W06).
 * Rule: every loop is bounded; no function here can hang. Polling only (no interrupts in stage 1).
 * Single CPU, not callable from interrupt context (same as ax_dma_alloc).
 * Spec refs: xHCI 1.2 section 4.9 (rings, cycle bit, Link TRB), 4.11.2 (command), 4.17 (event ring), 6.4 (TRBs).
 */
#ifndef AX_XHCI_RING_H
#define AX_XHCI_RING_H

#include <ax/types.h>

struct ax_xhci;                        /* W05 owns it; fields this file needs are listed below */

/* ---- TRB (16 bytes) --------------------------------------------------------------------- */
struct xhci_trb {
	u32 param_lo, param_hi;        /* parameter (64 bit, little endian halves) */
	u32 status;                    /* events: completion code in bits 31:24, residual/length in 23:0 */
	u32 control;                   /* bit0 cycle, bit1 TC (link) / ENT, bits 15:10 type, 31:24 slot (cmd/event) */
};
#define XHCI_TRB_SIZE           16u
#define XHCI_TRB_CYCLE          (1u << 0)
#define XHCI_TRB_LINK_TC        (1u << 1)          /* Toggle Cycle, Link TRB only */
#define XHCI_TRB_TYPE_SHIFT     10
#define XHCI_TRB_TYPE_MASK      0x3Fu
#define XHCI_TRB_TYPE(c)        (((c) >> XHCI_TRB_TYPE_SHIFT) & XHCI_TRB_TYPE_MASK)
#define XHCI_TRB_SLOT(c)        (((c) >> 24) & 0xFFu)
#define XHCI_TRB_EP(c)          (((c) >> 16) & 0x1Fu)          /* transfer event endpoint id (DCI) */
#define XHCI_TRB_CC(s)          (((s) >> 24) & 0xFFu)          /* completion code from status */
#define XHCI_TRB_RESID(s)       ((s) & 0xFFFFFFu)
#define XHCI_TRB_MK(type, flags) (((u32)(type) << XHCI_TRB_TYPE_SHIFT) | (flags))

/* TRB types */
#define XHCI_TRB_NORMAL         1u
#define XHCI_TRB_SETUP          2u
#define XHCI_TRB_DATA           3u
#define XHCI_TRB_STATUS         4u
#define XHCI_TRB_LINK           6u
#define XHCI_TRB_EVENT_DATA     7u
#define XHCI_TRB_NOOP           8u
#define XHCI_CMD_ENABLE_SLOT    9u
#define XHCI_CMD_DISABLE_SLOT   10u
#define XHCI_CMD_ADDRESS_DEV    11u
#define XHCI_CMD_CONFIG_EP      12u
#define XHCI_CMD_EVAL_CTX       13u
#define XHCI_CMD_RESET_EP       14u
#define XHCI_CMD_STOP_EP        15u
#define XHCI_CMD_SET_TR_DEQ     16u
#define XHCI_CMD_RESET_DEV      17u
#define XHCI_CMD_NOOP           23u
#define XHCI_EV_TRANSFER        32u
#define XHCI_EV_CMD_COMPLETE    33u
#define XHCI_EV_PORT_STATUS     34u
#define XHCI_EV_BW_REQUEST      35u
#define XHCI_EV_DOORBELL        36u
#define XHCI_EV_HOST_CTRL       37u
#define XHCI_EV_DEV_NOTIFY      38u
#define XHCI_EV_MFINDEX_WRAP    39u

/* Completion codes (xHCI table 6-90) */
#define XHCI_CC_SUCCESS         1u
#define XHCI_CC_DATA_BUFFER     2u
#define XHCI_CC_BABBLE          3u
#define XHCI_CC_USB_XACT        4u
#define XHCI_CC_TRB_ERROR       5u
#define XHCI_CC_STALL           6u
#define XHCI_CC_RESOURCE        7u
#define XHCI_CC_BANDWIDTH       8u
#define XHCI_CC_NO_SLOTS        9u
#define XHCI_CC_SLOT_NOT_EN     11u
#define XHCI_CC_EP_NOT_EN       12u
#define XHCI_CC_SHORT_PACKET    13u
#define XHCI_CC_PARAMETER       17u
#define XHCI_CC_CONTEXT_STATE   19u
#define XHCI_CC_EVENT_RING_FULL 21u
#define XHCI_CC_CMD_RING_STOPPED 24u
#define XHCI_CC_CMD_ABORTED     25u

/* ---- Errors (negative returns). Command failure keeps the raw code in the completion TRB. ---- */
#define XHCI_E_TIMEOUT   (-2)  /* no completion within the timeout; ring state stays consistent */
#define XHCI_E_CC        (-3)  /* completion code != success (look at the completion TRB / xhci_cc_name) */
#define XHCI_E_NOSLOTS   (-4)  /* completion code 9, no device slots available */
#define XHCI_E_BADARG    (-5)  /* NULL, wrong TRB type, bad size, ring not initialised */
#define XHCI_E_BUSY      (-6)  /* an earlier command never completed: the command ring is wedged (see xhci_cmd) */
#define XHCI_E_NOMEM     (-7)  /* ax_dma_alloc failed or placement rule violated */
#define XHCI_E_PROTO     (-8)  /* controller returned something impossible (slot id out of range, ...) */
#define XHCI_E_FULL      (-9)  /* ring has no free TRB (see xhci_ring_reclaim) */
#define XHCI_E_DEAD      (-10) /* controller halted (USBSTS.HCH), host system error (HSE) or gone (reads all ones): no doorbell was rung */

const char *xhci_cc_name(u32 cc);          /* never NULL, "unknown" for codes this file does not name */
int xhci_cc_to_err(u32 cc);                /* 0 for success, XHCI_E_NOSLOTS for 9, XHCI_E_CC otherwise */

/* ALL addresses in this API are BUS addresses (ax_phys_to_bus of the physical address): rings, TRB pointers
 * returned through trb_phys, event pointers (xhci_xfer_result.trb_phys, completion param). Identity today. */
/* ---- producer ring (command ring and transfer rings) ------------------------------------ */
struct xhci_ring;
/* One segment of ntrbs TRBs (16..256, last one is a Link TRB back to the start with Toggle Cycle),
 * 64-byte aligned, never crossing a 64 KiB boundary, zeroed. Producer cycle state starts at 1.
 * Returns NULL on failure. x supplies DMA flags (32-bit memory when the controller lacks AC64). */
struct xhci_ring *xhci_ring_new(struct ax_xhci *x, u32 ntrbs);
void xhci_ring_free(struct ax_xhci *x, struct xhci_ring *r);
u64 xhci_ring_phys(const struct xhci_ring *r);          /* BUS address of TRB 0 (what the controller sees; initial dequeue ptr) */
u64 xhci_ring_enq_phys(const struct xhci_ring *r);      /* BUS address of the next TRB to be written */
u8  xhci_ring_cycle(const struct xhci_ring *r);         /* producer cycle state for the next TRB */
u32 xhci_ring_free_trbs(const struct xhci_ring *r);
/* Write one TRB at the enqueue pointer. The caller passes control WITHOUT the cycle bit (it is
 * ignored if set); this function sets it, writes the control word last, and when the next slot is
 * the Link TRB it publishes the Link TRB (with the current cycle) and toggles. If trb_phys is not
 * NULL it receives the physical address of the TRB just written. Does NOT ring a doorbell.
 * Returns 0 or XHCI_E_FULL/XHCI_E_BADARG. Link and event TRB types are rejected. */
int xhci_ring_enqueue(struct xhci_ring *r, u64 param, u32 status, u32 control, u64 *trb_phys);
/* The controller has consumed everything enqueued so far (after the matching completion event):
 * make all TRBs free again. There is no hardware dequeue tracking in stage 1. */
void xhci_ring_reclaim(struct xhci_ring *r);

/* ---- per-controller state this layer keeps (allocated by xhci_rings_init, reached through x->rings) ---- */
#define XHCI_STASH_XFER   32u    /* transfer events held for a later xhci_xfer_wait */
struct xhci_cmd_result { u8 cc; u8 slot_id; u32 param_lo, param_hi; };   /* the interesting fields of a completion */

struct xhci_rings {
	struct xhci_ring *cmd;                 /* command ring */
	/* event ring, interrupter 0, one segment */
	struct xhci_trb *ev;                   /* virtual */
	u64 ev_phys;
	struct xhci_trb *erst;                 /* 1 entry, 16 bytes */
	u64 erst_phys;
	u32 ev_n;                              /* TRBs in the segment */
	u32 ev_deq;                            /* index of the next TRB to read */
	u8  ev_ccs;                            /* consumer cycle state */
	/* command bookkeeping */
	u64 cmd_pending_phys;                  /* phys of a command whose completion has not been seen, 0 = none */
	u32 cmd_timeout_us;                    /* default 5 000 000, in xhci_delay_us steps */
	/* unexpected-event handling */
	void (*port_cb)(void *ctx, u8 port_id);/* optional, called from xhci_cmd/xhci_xfer_wait/xhci_events_drain */
	void *port_ctx;
	u8  port_bitmap[32];                   /* port ids (1..255) with a pending Port Status Change Event */
	struct xhci_trb xfer_stash[XHCI_STASH_XFER];
	u32 xfer_head, xfer_count;
	/* counters, for tests and logs */
	bool busy_logged;                      /* the "command ring wedged" line was printed */
	bool dead_logged;                      /* the "controller dead" line was printed for this episode */
	struct xhci_cmd_result late;           /* completion that beat an abort, see xhci_cmd_late_result */
	bool late_valid;
	u32 n_late_completed, n_idle_restarts, n_idle_recheck; /* aborts that found the command completed / the ring idle */
	u32 n_aborts;                          /* successful xhci_cmd_abort calls */
	u32 n_events, n_cmd_ok, n_cmd_fail, n_timeouts;
	u32 n_bad_cycle_stop, n_unknown_type, n_stale_cmd, n_bad_ptr, n_bad_slot, n_stash_drop, n_unexpected;
};

/* ---- what this layer needs from W05's xhci_core.h (struct ax_xhci and accessors) -------------
 *   fields:  op_off, rt_off, db_off (byte offsets from the BAR base), max_slots, ac64, and `void *rings`
 *            (opaque, owned by this file: set by xhci_rings_init, cleared by xhci_rings_free; it points to a
 *            struct xhci_rings that is allocated with ax_kzalloc).
 *   accessors (all take byte offsets from the BAR base): xhci_rd32, xhci_wr32, xhci_wr64 (low dword first),
 *            xhci_delay_us, xhci_ring_doorbell(x, slot, target). No raw readl/writel here: W08's fake intercepts
 *            every register access.
 * Registers I touch: CRCR (op_off+0x18), interrupter 0 at rt_off+0x20 (ERSTSZ +8, ERSTBA +0x10, ERDP +0x18),
 * doorbells. Time is counted only in xhci_delay_us steps (20 us each), so tests with fake time finish instantly.
 * Order contract: W05 resets and halts the controller (CRR must be 0), sets DCBAAP and CONFIG; then calls
 * xhci_rings_init(); only then sets USBCMD.RS. */
#define XHCI_RINGS(x) ((struct xhci_rings *)(x)->rings)

/* Create the command ring (cmd_trbs) and the event ring + ERST (ev_trbs, one segment), both 16..256 TRBs; program
 * CRCR (RCS=1), ERSTSZ, ERDP, ERSTBA (ERSTBA last). Interrupter 0 is only programmed, IMAN.IE untouched (polled
 * mode). Returns 0 or a negative XHCI_E_*, logs one reason line, and leaks nothing on failure. */
int xhci_rings_init(struct ax_xhci *x, u32 cmd_trbs, u32 ev_trbs);
/* Free everything with the original sizes. The controller must be halted. Safe to call twice. */
void xhci_rings_free(struct ax_xhci *x);

/* ---- controller health ------------------------------------------------------------------------ */
/* Read USBSTS. Returns 0 when the controller can take doorbells, XHCI_E_DEAD when HCH or HSE is set or the read is
 * all ones (device gone). The first dead result of an episode logs ONE line naming `before` (what the caller was
 * about to do); a later alive reading re-arms the log. Callers that want a single log line for the whole driver
 * (W07's port scan) can call this instead of keeping their own flag. Reads one register, never loops. */
int xhci_ctrl_check(struct ax_xhci *x, const char *before);

/* ---- commands ---------------------------------------------------------------------------- */
/* Submit one command TRB (type 9..23 only, cycle bit ignored), ring doorbell 0, poll the event ring for
 * the matching Command Completion Event until x->rings.cmd_timeout_us elapses (bounded iterations too).
 * *completion (may be NULL) receives the completion event TRB (cc in status bits 31:24, slot id in control
 * bits 31:24, param = command TRB phys). Returns 0 on success, XHCI_E_NOSLOTS / XHCI_E_CC for a bad completion
 * code (logged with xhci_cc_name), XHCI_E_TIMEOUT, XHCI_E_BUSY, XHCI_E_PROTO (Enable Slot returned a slot id
 * outside 1..max_slots), XHCI_E_BADARG, XHCI_E_DEAD (controller halted / HSE / gone, checked BEFORE the TRB is
 * enqueued and the doorbell rung, and again on every empty poll pass, so a death after the doorbell returns at once
 * instead of waiting out the timeout). On timeout the command stays pending and the ring is WEDGED:
 * recovery is xhci_cmd_abort() or, if that fails, a controller reset plus
 * xhci_rings_free/xhci_rings_init, which is W05's call. Every later xhci_cmd gives a late completion one look (no
 * waiting): if it arrived the ring recovers by itself, otherwise it returns XHCI_E_BUSY at once (one log line), so N
 *  ports cost one timeout, not N.
 *
 * Recovery: xhci_cmd_abort() below (xHCI 4.6.1.2). Without it a lost completion wedges the ring (fail-fast above). */
int xhci_cmd(struct ax_xhci *x, const struct xhci_trb *in, struct xhci_trb *completion);

/* Abort the command that timed out (xHCI 4.6.1.2). Call it after xhci_cmd/xhci_cmd_submit returned XHCI_E_TIMEOUT.
 * Returns:
 *   0                    the ring is usable again. Either the command was aborted (CRCR.CA written, CRR cleared,
 *                        the Command Ring Stopped event cc 24 consumed, the cc 25 of the aborted command routed as a
 *                        late completion), or the controller was idle (CRR=0 before CA: the command ran and only
 *                        its completion was lost; nothing to abort, no CA written), or nothing was pending. In all
 *                        cases CRCR is re-written at the next free TRB with the producer cycle and the wedge is
 *                        gone. The effect of the command is unknown (an aborted or lost Enable Slot may have
 *                        allocated a slot).
 *   XHCI_ABORT_COMPLETED (1) the command completed after all (before or while CA was written). Its completion is
 *                        NOT lost: fetch it with xhci_cmd_late_result(), including the slot id of an Enable Slot,
 *                        and treat the command as having returned that completion. The ring is usable again.
 *   XHCI_E_DEAD          the controller is halted, in HSE or gone (nothing written, or the death was seen while
 *                        waiting); one log line.
 *   XHCI_E_TIMEOUT       CRR stayed 1, or no cc 24 came: the ring stays wedged, only a controller reset helps.
 *   XHCI_E_BADARG        NULL or no rings.
 * Time: bounded by two waits of about 5 s each (CRR=0, then the stop event), so about 10 s worst case; with a
 * healthy controller it returns after a few polling steps. A late event for the aborted TRB never matches a later
 * command: cmd_pending_phys is cleared and the next command uses a different TRB. cc 24 is not matched by TRB
 * pointer because what a real controller puts there is unverified, so a cc 24 posted during a LATER abort that
 * belongs to an earlier one would end that abort early (unverified, narrow: an abort consumes the events queued at
 * its start and the cc 24 that trails a won race, so it needs a cc 24 that arrives later than that). If CRR reads 0
 * at the start but 1 again after the short grace look (a stale first read), the normal abort path is taken.
 * UNVERIFIED against the xHCI text (written without the spec at hand, checked only on the MOCK fake): (1) the event
 * order cc 25 then cc 24 (this code only needs cc 24 and routes cc 25 as a late completion); (2) that CRR reads 0
 * when the ring is idle; (3) that software may re-write CRCR after the stop once CRR=0, and that its pointer must
 * then be 64-byte aligned (hence the skip to the next 64-byte boundary; the skipped slots get No-Op TRBs with the
 * current cycle: not needed for correctness according to W13's review, kept as harmless belt and braces, because a
 * slot left zero has cycle 0 and equals the next lap's producer cycle if the controller ever scanned it before the
 * driver rewrites it). Re-check against the spec and on real hardware. */
#define XHCI_ABORT_COMPLETED 1
int xhci_cmd_abort(struct ax_xhci *x);
/* After xhci_cmd_abort returned XHCI_ABORT_COMPLETED: the completion of the command (cc, slot id, parameter). 0, or
 * XHCI_E_BADARG when the last abort did not return XHCI_ABORT_COMPLETED. */
int xhci_cmd_late_result(struct ax_xhci *x, struct xhci_cmd_result *res);

/* Convenience wrapper, same semantics. */
int xhci_cmd_submit(struct ax_xhci *x, u64 param, u32 status, u32 control,
		    struct xhci_cmd_result *res, u32 timeout_ms);

/* ---- transfer events (W07) --------------------------------------------------------------- */
struct xhci_xfer_result { u8 cc; u8 slot, dci; u32 residual; u64 trb_phys; };
/* Wait for a Transfer Event of (slot, dci). Events for other endpoints are stashed (up to XHCI_STASH_XFER, then
 * dropped and counted), so one wait does not lose another's completion. Returns 0 when the event arrived with
 * any completion code (the caller decides: res->cc; success and short packet are 1 and 13), XHCI_E_TIMEOUT,
 * XHCI_E_BADARG (slot 0 / out of range, dci 0 or > 31), XHCI_E_DEAD (controller dead and nothing stashed for this endpoint:
 * an event already stashed is still delivered). The caller rings the endpoint doorbell itself (and should call
 * xhci_ctrl_check first). */
int xhci_xfer_wait(struct ax_xhci *x, u8 slot, u8 dci, struct xhci_xfer_result *res, u32 timeout_ms);

/* ---- other events ------------------------------------------------------------------------ */
void xhci_set_port_cb(struct ax_xhci *x, void (*cb)(void *ctx, u8 port_id), void *ctx);
/* Copy up to max pending Port Status Change port ids (1..255) into out and clear them; returns the count. */
int xhci_port_events_take(struct ax_xhci *x, u8 *out, int max);
/* Consume whatever events are waiting (at most one ring's worth) and route them; returns events consumed. */
int xhci_events_drain(struct ax_xhci *x);

/* One event ring step used by all of the above (exported for tests and fuzzing):
 * returns 1 and copies the next valid event into *ev (consumed, ERDP updated with EHB set when the batch ends),
 * 0 when no new event (cycle bit does not match). Never loops. */
int xhci_event_next(struct ax_xhci *x, struct xhci_trb *ev);
/* Route one event TRB: command completion is matched by the caller; this handles port status change
 * (bitmap + callback), transfer event stash, and counts unknown/ignored types. Returns the event type. */
u32 xhci_event_route(struct ax_xhci *x, const struct xhci_trb *ev);

#endif
