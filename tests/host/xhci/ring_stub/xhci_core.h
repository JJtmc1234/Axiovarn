/* SPDX-License-Identifier: MIT */
/* MOCK stand-in for W05's kernel/drivers/usb/xhci_core.h, used only until that header exists on main.
 * Only what xhci_ring.c needs. The real header takes precedence (quoted include searches the source dir first). */
#ifndef AX_TESTS_RING_STUB_XHCI_CORE_H
#define AX_TESTS_RING_STUB_XHCI_CORE_H
#include <ax/types.h>

struct ax_xhci {
	u32 op_off, rt_off, db_off;
	u8 max_slots;
	bool ac64;
	void *rings;       /* owned by xhci_ring.c */
	void *fake;        /* test hook: the fake controller behind the accessors */
};
u32 xhci_rd32(struct ax_xhci *x, u32 off);
void xhci_wr32(struct ax_xhci *x, u32 off, u32 v);
void xhci_wr64(struct ax_xhci *x, u32 off, u64 v);   /* low dword first */
void xhci_delay_us(struct ax_xhci *x, u32 us);
void xhci_ring_doorbell(struct ax_xhci *x, u8 slot, u8 target);
#endif
