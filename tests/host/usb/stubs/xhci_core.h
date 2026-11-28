/* SPDX-License-Identifier: MIT */
/* STUB of W05's kernel/drivers/usb/xhci_core.h (names from W05's interface message). Used only while the real
 * header is absent; xhci_port.c's quoted include finds the real one in kernel/drivers/usb first. */
#ifndef AX_XHCI_CORE_H
#define AX_XHCI_CORE_H
#include <ax/types.h>
struct ax_xhci {
	u8 max_ports, max_slots, max_slots_en;
	u16 max_intrs;
	bool ctx64, ac64;
	u32 ctx_size;
	u32 op_off, rt_off, db_off;
	u64 *dcbaa;
	u64 dcbaa_phys;
	u32 page_size;
};
#define XHCI_MS(n) ((n) * 1000u)
u32  xhci_rd32(struct ax_xhci *x, u32 off);
void xhci_wr32(struct ax_xhci *x, u32 off, u32 v);
bool xhci_wait32(struct ax_xhci *x, u32 off, u32 mask, u32 val, u32 timeout_us);
void xhci_delay_us(struct ax_xhci *x, u32 us);
u32  xhci_portsc_off(struct ax_xhci *x, int port0);
u32  xhci_portsc_rd(struct ax_xhci *x, int port0);
void xhci_portsc_update(struct ax_xhci *x, int port0, u32 set_bits, u32 ack_w1c);
void xhci_ring_doorbell(struct ax_xhci *x, u8 slot, u32 target);
void xhci_enumerate_ports(struct ax_xhci *x);
#endif
