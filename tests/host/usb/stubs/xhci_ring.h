/* SPDX-License-Identifier: MIT */
/* REDUCED STUB of W06's kernel/drivers/usb/xhci_ring.h: only what xhci_port.c uses, same names and values.
 * Used while the real header is absent from the tree. */
#ifndef AX_XHCI_RING_H
#define AX_XHCI_RING_H
#include <ax/types.h>
struct ax_xhci;
#define XHCI_TRB_TYPE_SHIFT 10
#define XHCI_TRB_MK(type, flags) (((u32)(type) << XHCI_TRB_TYPE_SHIFT) | (flags))
#define XHCI_TRB_SETUP 2u
#define XHCI_TRB_DATA 3u
#define XHCI_TRB_STATUS 4u
#define XHCI_CMD_ENABLE_SLOT 9u
#define XHCI_CMD_DISABLE_SLOT 10u
#define XHCI_CMD_ADDRESS_DEV 11u
#define XHCI_CMD_EVAL_CTX 13u
#define XHCI_CC_SUCCESS 1u
#define XHCI_CC_SHORT_PACKET 13u
#define XHCI_E_TIMEOUT (-2)
#define XHCI_E_CC (-3)
#define XHCI_E_NOSLOTS (-4)
#define XHCI_E_FULL (-9)
const char *xhci_cc_name(u32 cc);
struct xhci_ring;
struct xhci_ring *xhci_ring_new(struct ax_xhci *x, u32 ntrbs);
void xhci_ring_free(struct ax_xhci *x, struct xhci_ring *r);
u64 xhci_ring_phys(const struct xhci_ring *r);
int xhci_ring_enqueue(struct xhci_ring *r, u64 param, u32 status, u32 control, u64 *trb_phys);
void xhci_ring_reclaim(struct xhci_ring *r);
struct xhci_cmd_result { u8 cc; u8 slot_id; u32 param_lo, param_hi; };
int xhci_cmd_submit(struct ax_xhci *x, u64 param, u32 status, u32 control, struct xhci_cmd_result *res, u32 timeout_ms);
struct xhci_xfer_result { u8 cc; u8 slot, dci; u32 residual; u64 trb_phys; };
int xhci_xfer_wait(struct ax_xhci *x, u8 slot, u8 dci, struct xhci_xfer_result *res, u32 timeout_ms);
#endif
