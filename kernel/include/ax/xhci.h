/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/xhci.h - USB xHCI host controller, stage 1 (T031 slice B). Public interface.
 * Probe, reset and memory setup: W05 (xhci_core.c). Rings: W06. Ports and enumeration: W07.
 * Stage 1 has no class drivers; it finds root-port devices and reads their device descriptor. */
#ifndef AX_XHCI_H
#define AX_XHCI_H
#include <ax/types.h>

#define AX_XHCI_OK    0   /* controller found and running */
#define AX_XHCI_NONE  1   /* no xHCI controller on the PCI bus: not an error, the boot goes on */
#define AX_XHCI_E_ENUM (-3)  /* controller is running, but at least one attached device failed to enumerate */
/* other negatives: a step failed; one "xhci: ..." line says which. The kernel is never left hanging or panicked. */

struct ax_usb_devinfo {
    u8 port;                          /* 1-based root port number */
    u8 slot_id;
    u8 speed;                         /* xHCI PORTSC speed id: 1 FS, 2 LS, 3 HS, 4 SS */
    u8 dev_class, dev_subclass, dev_protocol;
    u16 vendor, product;
    u8 max_packet0;
    bool valid;
};

/* Find, reset, set up and start the first xHCI controller and enumerate its root ports.
 * Returns AX_XHCI_OK, AX_XHCI_NONE, AX_XHCI_E_ENUM or another negative error. An empty root port is a normal
 * result; AX_XHCI_E_ENUM means a device WAS attached on some port and its enumeration failed. In that case the
 * controller stays up and the other ports are usable. Calling it again returns the stored status without doing
 * anything; after a hard failure it returns a negative error without retrying. */
int ax_xhci_init(void);

/* Root ports of the controller (0 if none). */
int ax_xhci_port_count(void);
/* Fill *out for root port index n (0-based); 0 on success, -1 if n is out of range or nothing is attached. */
int ax_xhci_dev_info(int n, struct ax_usb_devinfo *out);
/* Implemented in kernel/drivers/usb/xhci_selftest.c, only with -DAX_BOOT_TEST (see that file for the line format).
 * Prints the AXV-TEST xhci suite from the driver's real results; returns the number of failed cases. */
int ax_xhci_selftest(void);
#endif
