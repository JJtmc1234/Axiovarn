/* SPDX-License-Identifier: GPL-3.0-only */
/* xhci_port.c - xHCI root port reset and device enumeration up to the device descriptor (T031 B, W07).
 * Steps per port: read PORTSC, reset, read speed, Enable Slot, build input context, Address Device,
 * Get Descriptor (8 bytes, then 18) on the EP0 control ring. No class drivers.
 * Every failure logs exactly one reason line, releases what it took, and moves on to the next port.
 *
 * Stage-1 limits (known, deliberate):
 *  - A command with no completion at all is aborted (xHCI 4.6.1.2). If the abort works the port counts as failed and the
 *    scan goes on; if it fails, enumeration ends (xhci_enumerate_ports returns -1) and the core must reset the
 *    controller. An aborted Enable Slot may leave one slot allocated that we cannot name (not released).
 *    A broken device does not cause this: the controller completes the command itself with an error code.
 *  - PORTSC speed ids 1..5 are taken to mean FS, LS, HS, SS, SSP. The real mapping comes from the Supported Protocol
 *    capability (PSI dwords). A port reporting any other speed id is logged and counted as failed.
 *  - The warm reset (WPR) is chosen from PORTSC speed >= 4 and link state Inactive. Speed can read 0 while the link
 *    is Inactive, so on hardware this should be decided by the port's protocol (USB 3) instead. Not done yet and
 *    not covered by a test (the fake has no Inactive start state).
 *  - A connected device may show CCS only after debounce and link training (tens of ms, USB 3 up to ~100 ms or
 *    more). The scan waits CCS_SETTLE_MS once before it reads any port; a device slower than that is missed. */
#include <ax/dma.h>
#include <ax/log.h>
#include <ax/xhci.h>
#include "xhci_core.h"
#include "xhci_ring.h"

/* PORTSC bits (xHCI 1.2 5.4.8) */
#define PORTSC_CCS   (1u << 0)
#define PORTSC_PED   (1u << 1)    /* RW1C: writing 1 DISABLES the port */
#define PORTSC_PR    (1u << 4)
#define PORTSC_PP    (1u << 9)
#define PORTSC_PRC   (1u << 21)
#define PORTSC_WPR   (1u << 31)
#define PORTSC_PLS(v)   (((v) >> 5) & 0xFu)
#define PORTSC_SPEED(v) (((v) >> 10) & 0xFu)
/* Change bits CSC PEC WRC OCC PRC PLC CEC (17..23): RW1C. */
#define PORTSC_CHANGE  0x00FE0000u
/* PORTSC writes go through xhci_portsc_update(), which keeps only the RWS/RW bits of the current value, so a
 * write never sets PED (RW1C: writing 1 DISABLES the port) or acks a change bit we did not name. */

#define PLS_U0       0u
#define PLS_INACTIVE 6u

/* TRB field bits not defined by xhci_ring.h */
#define TRB_IOC      (1u << 5)
#define TRB_ISP      (1u << 2)
#define TRB_IDT      (1u << 6)
#define TRB_DIR_IN   (1u << 16)
#define TRB_TRT_IN   (3u << 16)
#define TRB_SLOT(s)  ((u32)(s) << 24)
#define CC_SUCCESS   XHCI_CC_SUCCESS
#define CC_SHORT     XHCI_CC_SHORT_PACKET

/* Root ports scanned at most; more are logged and ignored. Internal cap, not part of the public header. */
#define AX_XHCI_MAX_PORTS 32

#define RESET_TIMEOUT_MS  500u
#define CMD_TIMEOUT_MS    1000u
#define XFER_TIMEOUT_MS   1000u
#define POWER_ON_MS       20u
#define RESET_RECOVERY_US 10000u
#define CCS_SETTLE_MS     100u

/* Zeroed, 64-byte aligned DMA memory. Below 4 GiB when the controller has no 64-bit addressing (HCCPARAMS1.AC64=0).
 * *bus receives the address the CONTROLLER must use (ax_phys_to_bus of the physical address). */
static void *dma_ctrl(const struct ax_xhci *x, size_t size, uint64_t *bus)
{
	uint64_t p = 0;
	void *v = ax_dma_alloc_flags(size, 64, x->ac64 ? 0u : AX_DMA_32BIT, &p);

	if (!v)
		return NULL;
	*bus = ax_phys_to_bus(p);
	return v;
}

static struct port_rec {
	struct ax_usb_devinfo info;
	struct xhci_ring *ep0;
	void *outctx;
	size_t outctx_size;
	uint64_t outctx_phys;
} g_port[AX_XHCI_MAX_PORTS];
static int g_nports;

/* Controller health. One policy for the whole driver: W06's xhci_ctrl_check (USBSTS HCH or HSE set, or all ones =
 * device gone, means dead), including its log-once flag and its one log line per death. Called before every port
 * scan, command and EP0 doorbell; once it reports dead, enumeration stops for good, the remaining ports are not
 * touched, and cleanup frees memory without sending commands. */
static bool ctrl_alive(struct ax_xhci *x, const char *before)
{
	return xhci_ctrl_check(x, before) == 0;
}

/* Set when a command times out or the ring layer reports XHCI_E_BUSY: a command never completed and W06's command ring is wedged.
 * Every later command would fail at once, so the scan stops like for a dead controller; recovery (controller reset and
 * ring re-init) is the core's job, not ours. W06 logs the line. */
static bool g_wedged;

/* A command timed out, so the command ring is wedged. Abort it (xHCI 4.6.1.2, W06's xhci_cmd_abort). If that works
 * the ring is usable again, the caller counts this port as failed and the scan goes on. If it fails (controller dead,
 * CRR never cleared) the scan ends like for a dead controller. Whether the aborted command executed is unknown: after
 * an aborted Enable Slot a slot may have been allocated whose id we never learned, and it stays allocated (at most
 * one slot per aborted Enable Slot). */
static int abort_pending(struct ax_xhci *x, int port)
{
	int rc = xhci_cmd_abort(x);

	if (rc == 0 || rc == XHCI_ABORT_COMPLETED)
		return rc;
	g_wedged = true;
	ax_log(AX_LOG_WARN, "xhci: port %d: command abort failed (error %d), the controller needs a reset", port, rc);
	return rc;
}

static bool ctrl_dead(struct ax_xhci *x)
{
	return xhci_ctrl_check(x, "cleanup") != 0;
}

/* A wait ended with XHCI_E_DEAD: the controller died after the doorbell. xhci_ctrl_check logs it once. */
static bool died(struct ax_xhci *x, int rc, const char *during)
{
	if (rc != XHCI_E_DEAD)
		return false;
	(void)ctrl_alive(x, during);
	return true;
}

static u32 lo32(u64 v) { return (u32)v; }
static u32 hi32(u64 v) { return (u32)(v >> 32); }

/* ---------- port reset ---------- */

/* 0 = port enabled and in U0, *speed filled; 1 = nothing attached; -1 = failed (one line logged). */
static int port_reset(struct ax_xhci *x, int i, u32 *speed)
{
	u32 v = xhci_portsc_rd(x, i);

	if (!(v & PORTSC_PP)) {
		xhci_portsc_update(x, i, PORTSC_PP, 0);
		xhci_delay_us(x, POWER_ON_MS * 1000u);
		v = xhci_portsc_rd(x, i);
		if (!(v & PORTSC_PP)) {
			ax_log(AX_LOG_WARN, "xhci: port %d: power on did not stick", i + 1);
			return -1;
		}
	}
	if (!(v & PORTSC_CCS)) {
		ax_log(AX_LOG_INFO, "xhci: port %d: empty", i + 1);
		return 1;
	}
	/* acknowledge stale change bits (write back only the ones we saw set; never PED) */
	if (v & PORTSC_CHANGE)
		xhci_portsc_update(x, i, 0, v & PORTSC_CHANGE);

	v = xhci_portsc_rd(x, i);
	{
		u32 rst = (PORTSC_SPEED(v) >= 4 && PORTSC_PLS(v) == PLS_INACTIVE) ? PORTSC_WPR : PORTSC_PR;
		xhci_portsc_update(x, i, rst, 0);
	}
	if (!xhci_wait32(x, xhci_portsc_off(x, i), PORTSC_PRC, PORTSC_PRC, XHCI_MS(RESET_TIMEOUT_MS))) {
		ax_log(AX_LOG_WARN, "xhci: port %d: reset did not complete in %u ms", i + 1, RESET_TIMEOUT_MS);
		return -1;
	}
	v = xhci_portsc_rd(x, i);
	xhci_portsc_update(x, i, 0, v & PORTSC_CHANGE);   /* clear PRC (and other seen change bits) */
	xhci_delay_us(x, RESET_RECOVERY_US);
	v = xhci_portsc_rd(x, i);
	if (!(v & PORTSC_CCS)) {
		ax_log(AX_LOG_WARN, "xhci: port %d: device gone after reset", i + 1);
		return -1;
	}
	if (!(v & PORTSC_PED)) {
		ax_log(AX_LOG_WARN, "xhci: port %d: port not enabled after reset (PORTSC=0x%x)", i + 1, v);
		return -1;
	}
	if (PORTSC_PLS(v) != PLS_U0) {
		ax_log(AX_LOG_WARN, "xhci: port %d: link state %u after reset, want U0", i + 1, PORTSC_PLS(v));
		return -1;
	}
	*speed = PORTSC_SPEED(v);
	if (*speed < 1 || *speed > 5) {
		ax_log(AX_LOG_WARN, "xhci: port %d: unknown speed id %u", i + 1, *speed);
		return -1;
	}
	return 0;
}

/* ---------- contexts ---------- */

static u32 default_mps0(u32 speed)
{
	switch (speed) {
	case 2: return 8;      /* LS */
	case 1: return 8;      /* FS: corrected from the descriptor when it differs */
	case 3: return 64;     /* HS */
	default: return 512;   /* SS, SSP */
	}
}

static volatile u32 *ctx_at(void *base, u32 idx, u32 cs)
{
	return (volatile u32 *)((u8 *)base + (size_t)idx * cs);
}

/* Input context layout: [0] input control, [1] slot, [2] EP0 (DCI 1). cs = 32 or 64 bytes. */
static void fill_input(void *in, u32 cs, int port0, u32 speed, u32 mps, u64 ring_phys)
{
	volatile u32 *ctrl = ctx_at(in, 0, cs);
	volatile u32 *slot = ctx_at(in, 1, cs);
	volatile u32 *ep0  = ctx_at(in, 2, cs);

	ctrl[0] = 0;                       /* drop flags */
	ctrl[1] = (1u << 0) | (1u << 1);   /* add slot + EP0 */
	slot[0] = (speed << 20) | (1u << 27);          /* route string 0, 1 context entry */
	slot[1] = ((u32)(port0 + 1) << 16);            /* root hub port number, 1-based */
	ep0[0] = 0;
	ep0[1] = (3u << 1) | (4u << 3) | (mps << 16);  /* CErr 3, type Control, max packet size */
	ep0[2] = lo32(ring_phys) | 1u;                 /* TR dequeue pointer, DCS = 1 */
	ep0[3] = hi32(ring_phys);
	ep0[4] = 8;                                    /* average TRB length */
}

/* ---------- control transfer ---------- */

static bool xfer_event_ok(int port, const char *stage, const struct xhci_xfer_result *r, u64 want_trb, bool allow_short)
{
	if (r->cc != CC_SUCCESS && !(allow_short && r->cc == CC_SHORT)) {
		ax_log(AX_LOG_WARN, "xhci: port %d: descriptor %s stage failed, cc=%u (%s)", port, stage, r->cc,
		       xhci_cc_name(r->cc));
		return false;
	}
	if (r->trb_phys != want_trb) {
		ax_log(AX_LOG_WARN, "xhci: port %d: descriptor %s stage event is for another TRB", port, stage);
		return false;
	}
	return true;
}

/* GET_DESCRIPTOR(device, len) on EP0. Returns 0 and the bytes actually received in *got, or -1 (one line logged). */
static int get_device_desc(struct ax_xhci *x, int port, u8 slot, struct xhci_ring *ring,
			   u64 buf_phys, u32 len, u32 *got)
{
	u64 setup = 0x80ull | (6ull << 8) | (0x0100ull << 16) | ((u64)len << 48);
	u64 t_data = 0, t_status = 0;
	struct xhci_xfer_result r;
	int rc = -1, wr;

	if (xhci_ring_enqueue(ring, setup, 8, XHCI_TRB_MK(XHCI_TRB_SETUP, TRB_IDT | TRB_TRT_IN), NULL) ||
	    xhci_ring_enqueue(ring, buf_phys, len, XHCI_TRB_MK(XHCI_TRB_DATA, TRB_DIR_IN | TRB_ISP | TRB_IOC), &t_data) ||
	    xhci_ring_enqueue(ring, 0, 0, XHCI_TRB_MK(XHCI_TRB_STATUS, TRB_IOC), &t_status)) {
		ax_log(AX_LOG_WARN, "xhci: port %d: EP0 ring full", port);
		goto out;
	}
	if (!ctrl_alive(x, "ringing the EP0 doorbell"))
		goto out;
	xhci_ring_doorbell(x, slot, 1);   /* DCI 1 = EP0 */

	wr = xhci_xfer_wait(x, slot, 1, &r, XFER_TIMEOUT_MS);
	if (wr) {
		if (!died(x, wr, "the descriptor data stage completed"))
			ax_log(AX_LOG_WARN, "xhci: port %d: descriptor data stage timed out", port);
		goto out;
	}
	if (!xfer_event_ok(port, "data", &r, t_data, true))
		goto out;
	if (r.residual > len) {
		ax_log(AX_LOG_WARN, "xhci: port %d: bad residual %u for %u byte read", port, r.residual, len);
		goto out;
	}
	*got = len - r.residual;
	wr = xhci_xfer_wait(x, slot, 1, &r, XFER_TIMEOUT_MS);
	if (wr) {
		if (!died(x, wr, "the descriptor status stage completed"))
			ax_log(AX_LOG_WARN, "xhci: port %d: descriptor status stage timed out", port);
		goto out;
	}
	if (!xfer_event_ok(port, "status", &r, t_status, false))
		goto out;
	rc = 0;
out:
	xhci_ring_reclaim(ring);   /* success: consumed. failure: the slot is torn down by the caller anyway */
	return rc;
}

/* One command, one log line on failure. 0 = completed with Success (res filled). */
static int run_cmd(struct ax_xhci *x, int port, const char *what, u32 control, u64 param,
		   struct xhci_cmd_result *res)
{
	int rc;

	if (!ctrl_alive(x, what))
		return -1;
	rc = xhci_cmd_submit(x, param, 0, control, res, CMD_TIMEOUT_MS);
	if (rc == 0)
		return 0;
	if (died(x, rc, what))
		return -1;
	if (rc == XHCI_E_BUSY) {
		g_wedged = true;
		return -1;
	}
	if (rc == XHCI_E_TIMEOUT) {
		int ab;

		ax_log(AX_LOG_WARN, "xhci: port %d: %s timed out", port, what);
		ab = abort_pending(x, port);
		if (ab == XHCI_ABORT_COMPLETED && xhci_cmd_late_result(x, res) == 0) {
			/* the command completed after all: its completion is the result (for Enable Slot, with the slot id) */
			if (res->cc == XHCI_CC_SUCCESS)
				return 0;
			rc = XHCI_E_CC;
		} else {
			if (ab == 0 && control == XHCI_TRB_MK(XHCI_CMD_ENABLE_SLOT, 0))
				ax_log(AX_LOG_WARN,
				       "xhci: port %d: the aborted Enable Slot may have allocated a slot that stays allocated", port);
			return -1;
		}
	}
	if (rc == XHCI_E_CC || rc == XHCI_E_NOSLOTS)
		ax_log(AX_LOG_WARN, "xhci: port %d: %s failed, cc=%u (%s)", port, what, res->cc, xhci_cc_name(res->cc));
	else
		ax_log(AX_LOG_WARN, "xhci: port %d: %s failed, error %d", port, what, rc);
	return -1;
}

/* ---------- one port ---------- */

static void release(struct ax_xhci *x, struct port_rec *pr, u8 slot, bool slot_enabled)
{
	struct xhci_cmd_result res;

	if (slot_enabled) {
		/* best effort; the reason for the failure was already logged. A dead controller gets no command.
		 * DCBAA[slot] stays until Disable Slot has completed: the controller may still read it until then. */
		if (!ctrl_dead(x) &&
		    xhci_cmd_submit(x, 0, 0, XHCI_TRB_MK(XHCI_CMD_DISABLE_SLOT, TRB_SLOT(slot)), &res, CMD_TIMEOUT_MS) ==
			    XHCI_E_TIMEOUT)
			abort_pending(x, pr->info.port ? pr->info.port : slot);
		x->dcbaa[slot] = 0;
	}
	if (pr->ep0)
		xhci_ring_free(x, pr->ep0);
	if (pr->outctx)
		ax_dma_free(pr->outctx, pr->outctx_size);
	pr->ep0 = NULL;
	pr->outctx = NULL;
	pr->info.valid = false;
}

/* Returns 0 when the port is empty or its device enumerated, 1 when a device was attached but enumeration failed. */
static int enumerate_one(struct ax_xhci *x, int i)
{
	struct port_rec *pr = &g_port[i];
	int port = i + 1;
	u32 speed = 0, cs = x->ctx_size, got = 0, mps;
	u8 slot = 0;
	bool slot_enabled = false;
	struct xhci_cmd_result res;
	void *in = NULL, *buf = NULL;
	uint64_t in_phys = 0, buf_phys = 0;
	size_t in_size = 33u * cs;
	volatile u8 *d;
	int rc;

	rc = port_reset(x, i, &speed);
	if (rc)
		return rc > 0 ? 0 : 1;   /* 1 = empty port, a normal result */

	if (run_cmd(x, port, "Enable Slot", XHCI_TRB_MK(XHCI_CMD_ENABLE_SLOT, 0), 0, &res))
		return 1;
	if (res.slot_id == 0 || res.slot_id > x->max_slots_en) {
		ax_log(AX_LOG_WARN, "xhci: port %d: Enable Slot returned invalid slot id %u (max %u)",
		       port, res.slot_id, x->max_slots_en);
		return 1;
	}
	slot = res.slot_id;
	slot_enabled = true;

	pr->outctx_size = 32u * cs;
	pr->outctx = dma_ctrl(x, pr->outctx_size, &pr->outctx_phys);
	in = dma_ctrl(x, in_size, &in_phys);
	buf = dma_ctrl(x, 64, &buf_phys);
	pr->ep0 = xhci_ring_new(x, 64);
	if (!pr->outctx || !in || !buf || !pr->ep0) {
		ax_log(AX_LOG_WARN, "xhci: port %d: out of memory for slot %u contexts", port, slot);
		goto fail;
	}
	mps = default_mps0(speed);
	fill_input(in, cs, i, speed, mps, xhci_ring_phys(pr->ep0));
	x->dcbaa[slot] = pr->outctx_phys;

	if (run_cmd(x, port, "Address Device", XHCI_TRB_MK(XHCI_CMD_ADDRESS_DEV, TRB_SLOT(slot)), in_phys, &res))
		goto fail;

	d = (volatile u8 *)buf;
	if (get_device_desc(x, port, slot, pr->ep0, buf_phys, 8, &got))
		goto fail;
	if (got < 8 || d[1] != 1 || d[0] < 8) {
		ax_log(AX_LOG_WARN, "xhci: port %d: short or bad descriptor header (got %u bytes, len %u type %u)",
		       port, got, d[0], d[1]);
		goto fail;
	}
	/* bMaxPacketSize0: SuperSpeed encodes 2^n */
	{
		u32 dm = d[7];
		u32 want = (speed >= 4) ? 512u : dm;
		bool ok;

		/* USB 2.0 5.5.3 / USB 3.x 9.6.1: LS 8; FS 8/16/32/64; HS 64; SS encodes 2^9 = 512 as 9 */
		switch (speed) {
		case 2:  ok = dm == 8; break;
		case 1:  ok = dm == 8 || dm == 16 || dm == 32 || dm == 64; break;
		case 3:  ok = dm == 64; break;
		default: ok = dm == 9; break;
		}
		if (!ok) {
			ax_log(AX_LOG_WARN, "xhci: port %d: invalid bMaxPacketSize0 %u for speed %u", port, dm, speed);
			goto fail;
		}
		if (want != mps) {
			volatile u32 *ctrl = ctx_at(in, 0, cs);
			volatile u32 *ep0 = ctx_at(in, 2, cs);

			ctrl[1] = (1u << 1);   /* add EP0 only */
			ep0[1] = (3u << 1) | (4u << 3) | (want << 16);
			if (run_cmd(x, port, "Evaluate Context", XHCI_TRB_MK(XHCI_CMD_EVAL_CTX, TRB_SLOT(slot)),
				    in_phys, &res))
				goto fail;
		}
		pr->info.max_packet0 = (u8)dm;
	}
	if (get_device_desc(x, port, slot, pr->ep0, buf_phys, 18, &got))
		goto fail;
	if (got < 18 || d[0] < 18 || d[1] != 1) {
		ax_log(AX_LOG_WARN, "xhci: port %d: short or bad device descriptor (got %u bytes, len %u type %u)",
		       port, got, d[0], d[1]);
		goto fail;
	}
	pr->info.port = (u8)port;
	pr->info.slot_id = slot;
	pr->info.speed = (u8)speed;
	pr->info.dev_class = d[4];
	pr->info.dev_subclass = d[5];
	pr->info.dev_protocol = d[6];
	pr->info.vendor = (u16)(d[8] | (d[9] << 8));
	pr->info.product = (u16)(d[10] | (d[11] << 8));
	pr->info.valid = true;
	ax_dma_free(in, in_size);
	ax_dma_free(buf, 64);
	ax_log(AX_LOG_INFO, "xhci: port %d: slot %u speed %u device %04x:%04x class %02x", port, slot, speed,
	       pr->info.vendor, pr->info.product, pr->info.dev_class);
	return 0;

fail:
	if (in)
		ax_dma_free(in, in_size);
	if (buf)
		ax_dma_free(buf, 64);
	release(x, pr, slot, slot_enabled);
	return 1;
}

/* Returns the number of ports where a device was attached but enumeration failed (0 when everything attached
 * enumerated, and when nothing is attached), or -1 when the controller halted or reported a host system error, which
 * makes the remaining ports unreachable. An empty port is a normal result and is not counted. */
int xhci_enumerate_ports(struct ax_xhci *x)
{
	int n = x->max_ports;
	int i, failed = 0;

	for (i = 0; i < AX_XHCI_MAX_PORTS; i++)
		g_port[i] = (struct port_rec){ 0 };
	if (n > AX_XHCI_MAX_PORTS) {
		ax_log(AX_LOG_WARN, "xhci: %d root ports, only the first %d are scanned", n, AX_XHCI_MAX_PORTS);
		n = AX_XHCI_MAX_PORTS;
	}
	g_nports = n;
	g_wedged = false;
	if (!ctrl_alive(x, "waiting for connections"))
		return -1;
	xhci_delay_us(x, CCS_SETTLE_MS * 1000u);   /* let attached devices show CCS (debounce, link training) */
	for (i = 0; i < n; i++) {
		if (g_wedged || !ctrl_alive(x, "scanning the port"))
			return -1;
		failed += enumerate_one(x, i);
	}
	return (g_wedged || ctrl_dead(x)) ? -1 : failed;
}

/* Release everything the enumerated devices hold (EP0 rings, output contexts, DCBAA entries) and forget them.
 * Call before xhci_rings_free() (the Disable Slot commands need the command ring). Safe to call twice. */
void xhci_ports_free(struct ax_xhci *x)
{
	int i;

	for (i = 0; i < g_nports; i++) {
		struct port_rec *pr = &g_port[i];

		if (pr->info.valid)
			release(x, pr, pr->info.slot_id, true);
		*pr = (struct port_rec){ 0 };
	}
	g_nports = 0;
}

int ax_xhci_port_count(void)
{
	return g_nports;
}

int ax_xhci_dev_info(int n, struct ax_usb_devinfo *out)
{
	if (n < 0 || n >= g_nports || !out || !g_port[n].info.valid)
		return -1;
	*out = g_port[n].info;
	return 0;
}
