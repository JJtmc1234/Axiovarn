// SPDX-License-Identifier: GPL-3.0-only
/* xhci_selftest.c - T031 slice B QEMU self-test of the real xHCI driver (L01-W05).
 *
 * Built only with -DAX_BOOT_TEST. Uses nothing but the public API (ax/xhci.h, ax/pci.h): ax_xhci_init(),
 * ax_xhci_port_count(), ax_xhci_dev_info(). Every line comes from the driver's own results, not from a stand-in.
 * It never panics; the verdict belongs to the harness and tests/boot/xhci-q35-run.sh, which parses:
 *   AXV-TEST BEGIN xhci
 *   xhci: controller VVVV:DDDD at BB:DD.F     (only if a class 0c0330 function exists)
 *   xhci: none                                 (no controller; then no controller/port/device line)
 *   xhci: port N connected|empty               (every root port, 1-based)
 *   xhci: device port N VVVV:DDDD class CC slot S speed V
 *   AXV-TEST PASS|FAIL xhci.<case> ...
 *   AXV-TEST END xhci pass=P fail=F skip=S
 * Cases: init (OK, or "none" when the machine has no controller), enumerate (no attached device failed:
 * ax_xhci_init must not return AX_XHCI_E_ENUM or another error), ports (a running controller reports >= 1 port).
 * Returns the number of failed cases. Kmain glue (L06): under AX_BOOT_TEST call it after ax_pci_init(). */
#ifdef AX_BOOT_TEST
#include <ax/types.h>
#include <ax/printk.h>
#include <ax/pci.h>
#include <ax/xhci.h>
#include "../../../tests/boot/include/axv_test.h"

int ax_xhci_selftest(void)
{
	axv_test_ctx t;
	const struct ax_pci_dev *pd;
	int rc, n, i;
	bool devices_ok = true;

	axv_test_begin(&t, "xhci");
	pd = ax_pci_find_class(0x0c0330u, 0xFFFFFFu, 0);
	if (pd) {
		axv_test_dirty();
		printk("xhci: controller %04x:%04x at %02x:%02x.%x\n", (unsigned)pd->vendor, (unsigned)pd->device,
		       (unsigned)pd->addr.bus, (unsigned)pd->addr.dev, (unsigned)pd->addr.fn);
	}
	rc = ax_xhci_init();
	axv_test_dirty();
	if (rc == AX_XHCI_NONE) {
		printk("xhci: none\n");
		axv_test_dirty();
		if (pd)
			axv_test_fail(&t, "init", "a class 0c0330 function exists but the driver reports none");
		else
			axv_test_pass(&t, "init");
		return axv_test_end(&t);
	}
	if (rc == AX_XHCI_OK) {
		axv_test_pass(&t, "init");
	} else if (rc == AX_XHCI_E_ENUM) {
		axv_test_pass(&t, "init");     /* the controller itself came up; the enumerate case carries the failure */
		axv_test_fail(&t, "enumerate", "a device was attached but its enumeration failed (AX_XHCI_E_ENUM)");
		devices_ok = false;
	} else {
		axv_test_fail(&t, "init", "ax_xhci_init failed (see the 'xhci:' lines above)");
		return axv_test_end(&t);
	}
	if (devices_ok)
		axv_test_pass(&t, "enumerate");

	n = ax_xhci_port_count();
	for (i = 0; i < n; i++) {
		struct ax_usb_devinfo di;

		if (ax_xhci_dev_info(i, &di) == 0 && di.valid) {
			printk("xhci: port %d connected\n", i + 1);
			printk("xhci: device port %d %04x:%04x class %02x slot %u speed %u\n", i + 1, (unsigned)di.vendor,
			       (unsigned)di.product, (unsigned)di.dev_class, (unsigned)di.slot_id, (unsigned)di.speed);
		} else {
			printk("xhci: port %d empty\n", i + 1);
		}
	}
	axv_test_dirty();
	if (n >= 1)
		axv_test_pass(&t, "ports");
	else
		axv_test_fail(&t, "ports", "running controller reports no root port");
	return axv_test_end(&t);
}
#else
typedef int ax_xhci_selftest_unused;   /* keep the translation unit non-empty without AX_BOOT_TEST */
#endif
