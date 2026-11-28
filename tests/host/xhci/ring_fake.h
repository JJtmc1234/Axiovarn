/* SPDX-License-Identifier: MIT */
/* MOCK: a minimal xHCI controller model for the ring-layer tests. NOT hardware. Owner: L01-W06.
 * Stopgap until W08's shared fake (tests/host/xhci/fakexhci.h) can take these tests; the assertions in
 * test_ring.c are written against behaviour (ring contents, ERDP, cycle bits), not against this model. */
#ifndef AX_TESTS_RING_FAKE_H
#define AX_TESTS_RING_FAKE_H
#include <stdint.h>
#include <stddef.h>
#include <ax/xhci_hw.h>
#include "xhci_core.h"
#include "xhci_ring.h"

#define RF_MAX_LOG 512
struct rf_wr { uint32_t off; uint64_t val; };

struct rf {
	struct ax_xhci_hw hw;
	/* registers as the driver programmed them */
	uint64_t crcr, erstba, erdp; uint32_t erstsz;
	int crr;                          /* value returned in CRCR bit 3 */
	struct rf_wr log[RF_MAX_LOG]; unsigned nlog;       /* every register write, in order */
	/* command ring consumer */
	uint64_t cdeq; int ccs; int cmd_armed;
	/* event ring producer */
	struct xhci_trb *ev; uint64_t ev_bus; uint32_t ev_n, prod; int pcs;
	/* knobs */
	int script_cc, script_cc_n;       /* next n commands complete with this code */
	int stuck_n;                      /* next n commands reached never complete: CRR stays 1 until CRCR.CA/CS */
	int stuck; uint64_t stuck_at;     /* currently stuck on the TRB at this bus address */
	int ca_mode;                      /* 0: CA yields cc25 then cc24; 1: only cc24; 2: no event at all; 3: CA ignored, CRR stays 1; 4: the command completes as CA arrives (completion only); 5: completion, then a cc 24 */
	int crr_stale_reads;              /* the next n CRCR reads show CRR=0 although the ring is running (stale read) */
	int ca_delay_reads;               /* the stop completes only after this many CRCR reads (CRR stays 1 meanwhile) */
	int ca_pending_reads, ca_pending_v;
	int hse_on_ca;                    /* CA kills the controller instead: HSE+HCH, CRR stays 1 */
	unsigned n_zero_trb, n_aborts, n_ca_idle, n_crcr_while_crr;
	int swallow_n;                    /* next n completions are never posted (timeout) */
	int hold_n;                       /* next n completions are held until rf_release */
	struct xhci_trb held[8]; int nheld;
	uint32_t usbsts;                  /* value read from USBSTS (bit0 HCH, bit2 HSE); 0 = running */
	unsigned hse_on_db0;              /* >0: the Nth doorbell-0 write finds the controller dying: HSE+HCH, nothing processed */
	unsigned db0_seen;
	unsigned n_usbsts_reads;
	unsigned n_bad_dma;               /* the driver gave the controller an address that is not in a live DMA block */
	int slot_override;                /* >=0: Enable Slot returns this slot id */
	uint8_t next_slot;
	/* observations */
	unsigned n_db0, n_db_other, n_cmds, n_links, n_toggles, n_ev_posted, n_ev_full, n_cmd_stalls, n_erdp_writes;
	unsigned n_erdp_no_ehb, n_erdp_outside, n_bad_width;
	unsigned long delay_calls; uint64_t now_us;
	uint32_t last_cmd_type;
};

struct rf *rf_new(void);
void rf_free(struct rf *f);
void rf_attach(struct rf *f, struct ax_xhci *x);
int rf_post(struct rf *f, struct xhci_trb t);                       /* post a valid event now; 0 or -1 if full */
void rf_release(struct rf *f);                                      /* post held completions */

#include "ring_mem.h"
#endif
