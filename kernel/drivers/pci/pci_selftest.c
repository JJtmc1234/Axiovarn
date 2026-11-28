// SPDX-License-Identifier: GPL-3.0-only
/* kernel/drivers/pci/pci_selftest.c - T022 QEMU integration self-test (L01-W09).
 *
 * Enumerates the REAL PCI bus of a QEMU q35 guest and prints AXV-TEST markers for
 * suite "pci". It uses the contract in kernel/include/ax/pci.h.
 * Nothing here is mocked: every result comes from config-space reads on the guest bus.
 * With a virtio-blk attached (tests/boot/pci-q35-run.sh, see tests/boot/pci/pci-q35.case.manual)
 * all 17 cases are strict. On the shared test ISO WITHOUT one (5 functions) the 7 cases that
 * need the device SKIP with a reason (pass=7 fail=0 skip=7); the dedicated runner rejects that
 * log. A failing selftest only reports through AXV-TEST lines (never panics): the verdict
 * belongs to the harness and parser.
 *
 * Returns the number of failed cases (0 = all passed).
 *
 * Integration glue (decided with L06; NOT committed here, kmain is L06's file):
 *   kmain: ax_mm_early_init() must have run (else ECAM cannot map tables and ax_pci_init
 *          silently falls back to legacy); then ax_pci_init(); then, under AX_BOOT_TEST,
 *          ax_debug_exit(ax_pci_selftest() ? AX_EXIT_FAIL : AX_EXIT_PASS).
 *   build: -DAX_BOOT_TEST. Run: tests/boot/pci-q35-run.sh ISO (virtio-blk attached).
 * TEMPORARY: axv_test.h is included by relative path from tests/boot/include/; it is
 * to move to kernel/include/ax/ (L08 to decide), then this include changes to <ax/axv_test.h>.
 * Case pci.backend_ecam FAILs on q35 unless ax_pci_backend_name() is "ecam", so a legacy
 * fallback cannot hide (the reason for a fallback is in the "pci: ECAM unavailable" line).
 */
#include <ax/types.h>
#include <ax/printk.h>
#include <ax/pci.h>
#include "../../../tests/boot/include/axv_test.h"

#define Q35_HOST_BRIDGE_VENDOR 0x8086
#define Q35_HOST_BRIDGE_DEVICE 0x29c0
#define ICH9_LPC_DEVICE        0x2918
#define VIRTIO_VENDOR          0x1af4
#define VIRTIO_BLK_LEGACY      0x1001
#define VIRTIO_BLK_MODERN      0x1042
#define PCI_CAP_VENDOR         0x09
#define PCI_CLASS_HOST_BRIDGE  0x060000u

static struct ax_pci_dev devs[AX_PCI_MAX_DEVS];

static bool str_is(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

static bool addr_eq(struct ax_pci_addr a, u16 seg, u8 bus, u8 dev, u8 fn)
{
	return a.seg == seg && a.bus == bus && a.dev == dev && a.fn == fn;
}

static const struct ax_pci_dev *find_virtio_blk(void)
{
	const struct ax_pci_dev *d = ax_pci_find(VIRTIO_VENDOR, VIRTIO_BLK_MODERN, 0);

	if (d == NULL)
		d = ax_pci_find(VIRTIO_VENDOR, VIRTIO_BLK_LEGACY, 0);
	return d;
}

/* Exact device list of the pci-q35 scenario, in bus order (observed on real QEMU q35, see evidence). */
static const struct {
	u8 dev, fn;
	u16 vendor, device;
	u32 class_code;
} q35_expected[6] = {
	{ 0x00, 0, 0x8086, 0x29c0, 0x060000 }, /* host bridge */
	{ 0x01, 0, 0x1234, 0x1111, 0x030000 }, /* std VGA */
	{ 0x02, 0, 0x1af4, 0x1001, 0x010000 }, /* virtio-blk (transitional) */
	{ 0x1f, 0, 0x8086, 0x2918, 0x060100 }, /* ICH9 LPC */
	{ 0x1f, 2, 0x8086, 0x2922, 0x010601 }, /* ICH9 AHCI */
	{ 0x1f, 3, 0x8086, 0x2930, 0x0c0500 }, /* ICH9 SMBus */
};

int ax_pci_selftest(void)
{
	axv_test_ctx t;
	int n, i, j;
	bool dup = false, badid = false;
	const struct ax_pci_dev *d;
	bool have_vblk;

	axv_test_begin(&t, "pci");
	n = ax_pci_enumerate(devs, AX_PCI_MAX_DEVS);
	axv_test_dirty();
	printk("pci: enumerated %d device(s)\n", n);
	for (i = 0; i < n && i < AX_PCI_MAX_DEVS; i++)
		printk("pci: %02x:%02x.%u %04x:%04x class=%06x hdr=%02x\n",
		       (unsigned)devs[i].addr.bus, (unsigned)devs[i].addr.dev,
		       (unsigned)devs[i].addr.fn, (unsigned)devs[i].vendor,
		       (unsigned)devs[i].device, (unsigned)devs[i].class_code,
		       (unsigned)devs[i].header_type);

	{
		const char *be = ax_pci_backend_name();

		if (str_is(be, "ecam"))
			axv_test_pass(&t, "backend_ecam");
		else if (str_is(be, "legacy"))
			axv_test_fail(&t, "backend_ecam", "backend is legacy, expected ecam on q35 (ECAM init fell back, see 'pci: ECAM unavailable' line)");
		else
			axv_test_fail(&t, "backend_ecam", "backend is neither ecam nor legacy (ax_pci_init not run?)");
	}
	/* The pci-q35 case boots plain `-machine q35` + std VGA + one virtio-blk: exactly 6 functions
	 * (host bridge, VGA, virtio-blk, ICH9 LPC, SATA, SMBus). Observed on real QEMU, see evidence.
	 * Other boot cases use the same test ISO WITHOUT a virtio-blk (5 functions), so the checks that
	 * need the virtio-blk are decided by a bus scan, never assumed: absent -> SKIP with a reason
	 * (a skip is not a pass and not a fail). The dedicated case (tests/boot/pci-q35-run.sh) still
	 * requires "pci: virtio-blk present" and skip=0, so it cannot go green on skips. */
	have_vblk = (find_virtio_blk() != NULL);
	printk("pci: virtio-blk %s\n", have_vblk ? "present" : "absent, dependent checks skipped");
	if (have_vblk)
		AXV_CHECK(&t, "enumerate_count_6", n == 6);
	else
		axv_test_skip(&t, "enumerate_count_6", "no virtio-blk on the bus (6 functions need it)");

	for (i = 0; i < n && i < AX_PCI_MAX_DEVS; i++) {
		if (devs[i].vendor == 0xffff || devs[i].vendor == 0)
			badid = true;
		for (j = i + 1; j < n && j < AX_PCI_MAX_DEVS; j++)
			if (addr_eq(devs[j].addr, devs[i].addr.seg, devs[i].addr.bus,
				    devs[i].addr.dev, devs[i].addr.fn))
				dup = true;
	}
	{
		bool exact = (n == 6);

		for (i = 0; exact && i < 6; i++)
			if (devs[i].addr.seg != 0 || devs[i].addr.bus != 0 ||
			    devs[i].addr.dev != q35_expected[i].dev || devs[i].addr.fn != q35_expected[i].fn ||
			    devs[i].vendor != q35_expected[i].vendor || devs[i].device != q35_expected[i].device ||
			    devs[i].class_code != q35_expected[i].class_code)
				exact = false;
		if (have_vblk)
			AXV_CHECK(&t, "q35_device_table_exact", exact);
		else
			axv_test_skip(&t, "q35_device_table_exact", "no virtio-blk on the bus (table lists it)");
		/* A skip must not hide a real failure: without virtio-blk the other five q35 functions
		 * must still all be there. Reported only when one is missing (a FAIL), so the no-device
		 * boot keeps its exact pass/skip counts. */
		if (!have_vblk) {
			for (i = 0; i < 6; i++)
				if (i != 2 && ax_pci_find(q35_expected[i].vendor, q35_expected[i].device, 0) == NULL)
					axv_test_fail(&t, "q35_base_devices_present", "a non-virtio q35 function is missing");
		}
	}
	AXV_CHECK(&t, "no_absent_ids", !badid);
	AXV_CHECK(&t, "no_duplicate_addrs", !dup);

	d = ax_pci_find(Q35_HOST_BRIDGE_VENDOR, Q35_HOST_BRIDGE_DEVICE, 0);
	AXV_CHECK(&t, "host_bridge_found", d != NULL);
	if (d != NULL) {
		AXV_CHECK(&t, "host_bridge_at_00_00_0", addr_eq(d->addr, 0, 0, 0, 0));
		AXV_CHECK(&t, "host_bridge_class", d->class_code == PCI_CLASS_HOST_BRIDGE);
	} else {
		axv_test_skip(&t, "host_bridge_at_00_00_0", "host bridge not found");
		axv_test_skip(&t, "host_bridge_class", "host bridge not found");
	}

	d = ax_pci_find(Q35_HOST_BRIDGE_VENDOR, ICH9_LPC_DEVICE, 0);
	AXV_CHECK(&t, "ich9_lpc_at_00_1f_0", d != NULL && addr_eq(d->addr, 0, 0, 0x1f, 0));

	d = find_virtio_blk();
	if (have_vblk)
		AXV_CHECK(&t, "virtio_blk_found", d != NULL);
	else
		axv_test_skip(&t, "virtio_blk_found", "no virtio-blk on the bus");
	if (d != NULL) {
		struct ax_pci_dev v = *d; /* probe on a copy; the table stays const */
		int bar, with_size = 0;

		u32 bars_before[6];
		int k0;

		for (k0 = 0; k0 < 6; k0++)
			bars_before[k0] = ax_pci_read32(v.addr, (u16)(0x10 + 4 * k0));
		AXV_CHECK(&t, "virtio_blk_on_bus0", v.addr.bus == 0);
		if (ax_pci_probe_bars(&v) < 0) {
			axv_test_fail(&t, "virtio_blk_bar_size", "probe_bars failed");
		} else {
			for (bar = 0; bar < 6; bar++)
				if (v.bar[bar].type != AX_PCI_BAR_NONE && v.bar[bar].size != 0)
					with_size++;
			axv_test_dirty();
			for (bar = 0; bar < 6; bar++)
				if (v.bar[bar].type != AX_PCI_BAR_NONE)
					printk("pci: virtio-blk bar%d type=%d size=0x%llx\n", bar,
					       (int)v.bar[bar].type,
					       (unsigned long long)v.bar[bar].size);
			AXV_CHECK(&t, "virtio_blk_bar_size", with_size > 0);
			/* Observed layout of QEMU's transitional virtio-blk: BAR0 io 0x80, BAR1 mem32 0x1000, BAR4 mem64 0x4000. */
			AXV_CHECK(&t, "virtio_blk_bar4_mem64_0x4000",
				  v.device == VIRTIO_BLK_LEGACY && v.bar[4].type == AX_PCI_BAR_MEM64 &&
				  v.bar[4].size == 0x4000);
			AXV_CHECK(&t, "virtio_blk_bar0_io_0x80",
				  v.bar[0].type == AX_PCI_BAR_IO && v.bar[0].size == 0x80);
			/* Probing must leave the BAR registers as they were. */
			{
				u32 after[6];
				int k;
				bool same = true;

				for (k = 0; k < 6; k++)
					after[k] = ax_pci_read32(v.addr, (u16)(0x10 + 4 * k));
				for (k = 0; k < 6; k++)
					if (after[k] != bars_before[k])
						same = false;
				AXV_CHECK(&t, "virtio_blk_bars_unchanged_by_probe", same);
			}
		}
		AXV_CHECK(&t, "virtio_blk_msix_cap", ax_pci_find_cap(&v, 0x11) != 0);
		/* Real q35 run: the transitional id 1001 also carries the virtio vendor caps
		 * (BAR4 is the modern window), so check it for both ids. */
		AXV_CHECK(&t, "virtio_blk_vendor_cap", ax_pci_find_cap(&v, PCI_CAP_VENDOR) != 0);
	} else {
		axv_test_skip(&t, "virtio_blk_on_bus0", "no virtio-blk");
		axv_test_skip(&t, "virtio_blk_bar_size", "no virtio-blk");
		axv_test_skip(&t, "virtio_blk_msix_cap", "no virtio-blk");
		axv_test_skip(&t, "virtio_blk_vendor_cap", "no virtio-blk");
	}

	return axv_test_end(&t);
}
