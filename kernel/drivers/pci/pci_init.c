// SPDX-License-Identifier: GPL-3.0-only
/* PCI bring-up (L01-W04, T022): ax_pci_init().
 *
 * Backend: ECAM if W03's MCFG parse + mapping succeed, else legacy port I/O.
 * Then enumerate (pci_enum.c prints one line per device) and probe BARs.
 * Never fatal: every failure path logs and returns a negative value, boot goes on.
 * Called once by kmain; calling it again re-enumerates.
 *
 * ECAM hook: W03's `int ax_pci_ecam_init(struct ax_pci_ops *ops)` returns the MCFG region
 * count (>0) and fills *ops, or a negative error. A failed ECAM falls back to legacy.
 * Both ax_pci_ecam_init (W03) and ax_pci_probe_bars (W05) are strong references on
 * purpose: a kernel built without those files must fail to link, not silently run legacy.
 */
#include <ax/types.h>
#include <ax/printk.h>
#include <ax/pci.h>
#include "pci_enum.h"
#include "pci_legacy.h"
#include "pci_ecam.h"

static const char *s_backend = "none";

const char *ax_pci_backend_name(void)
{
	return s_backend;
}

/* Why ECAM was not used, in words, from W03's AX_MCFG_E_* codes (0 = no regions). */
static const char *ecam_why(int rc)
{
	switch (rc) {
	case 0:                return "MCFG has no usable regions";
	case AX_MCFG_E_NORSDP: return "no RSDP from the bootloader";
	case AX_MCFG_E_MAP:    return "could not map an ACPI table or ECAM bus (is the MMIO mapper initialised?)";
	case AX_MCFG_E_RSDP:   return "RSDP is malformed (signature, checksum or length)";
	case AX_MCFG_E_NOROOT: return "no usable XSDT/RSDT";
	case AX_MCFG_E_NOMCFG: return "no valid MCFG table";
	default:               return "unknown error";
	}
}

static const char *bar_type(u8 t)
{
	switch (t) {
	case AX_PCI_BAR_IO:    return "io";
	case AX_PCI_BAR_MEM32: return "mem32";
	case AX_PCI_BAR_MEM64: return "mem64";
	default:               return "none";
	}
}

int ax_pci_init(void)
{
	const char *backend = "legacy";
	struct ax_pci_dev *t;
	int n, i, b, probe_fail = 0;

	static struct ax_pci_ops ecam_ops;   /* ax_pci_set_ops copies, static keeps ctx simple */
	int regions = 0;

	n = -1;
	if ((regions = ax_pci_ecam_init(&ecam_ops)) > 0) {
		ax_pci_set_ops(&ecam_ops);
		backend = "ecam";
		s_backend = backend;
		n = ax_pci_enumerate(NULL, 0);
		/* A parsed MCFG does not mean ECAM works: a failed per-bus mmio map reads as
		 * all-ones (W03 policy), or MCFG may lack segment 0 / bus 0. No device at all
		 * (not even a host bridge) means ECAM is not usable here; try legacy. */
		if (n <= 0)
			printk("pci: ECAM enumerated 0 devices (%d region(s) parsed; check MMIO mapper and MCFG bus range), using legacy\n",
			       regions);
	} else {
		printk("pci: ECAM unavailable (%d: %s), using legacy\n", regions, ecam_why(regions));
	}
	if (n <= 0) {
		ax_pci_legacy_register();
		backend = "legacy";
		s_backend = backend;
		n = ax_pci_enumerate(NULL, 0);
	}
	printk("pci: backend %s, %d device(s)\n", backend, n);
	if (n <= 0)
		return n < 0 ? n : -1;   /* an empty bus is a failure worth reporting, not a halt */

	t = ax_pci_table(&n);
	for (i = 0; i < n; i++) {
		struct ax_pci_dev *d = &t[i];

		if (ax_pci_probe_bars(d) < 0) {
			printk("pci %02x:%02x.%x BAR probe failed\n",
			       d->addr.bus, d->addr.dev, d->addr.fn);
			probe_fail++;
			continue;
		}
		for (b = 0; b < AX_PCI_NUM_BARS; b++) {
			if (d->bar[b].type == AX_PCI_BAR_NONE)
				continue;
			printk("pci %02x:%02x.%x bar%d %s base %016llx size %llx%s\n",
			       d->addr.bus, d->addr.dev, d->addr.fn, b, bar_type(d->bar[b].type),
			       (unsigned long long)d->bar[b].base,
			       (unsigned long long)d->bar[b].size,
			       d->bar[b].prefetchable ? " pf" : "");
		}
	}
	return probe_fail ? -2 : 0;
}
