/* SPDX-License-Identifier: MIT */
/* STUB of W05's public header kernel/include/ax/xhci.h, used by tests/host/usb only while the real one is not in
 * the tree (run.sh puts the real kernel/include first). Layout of struct ax_usb_devinfo as agreed with W05. */
#ifndef AX_XHCI_H
#define AX_XHCI_H
#include <ax/types.h>
struct ax_usb_devinfo {
	u8 port, slot_id, speed;
	u8 dev_class, dev_subclass, dev_protocol;
	u16 vendor, product;
	u8 max_packet0;
	bool valid;
};
int ax_xhci_init(void);
int ax_xhci_port_count(void);
int ax_xhci_dev_info(int n, struct ax_usb_devinfo *out);
#endif
