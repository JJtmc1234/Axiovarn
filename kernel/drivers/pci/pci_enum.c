// SPDX-License-Identifier: GPL-3.0-only
/* PCI enumeration (L01-W04, T022).
 *
 * Depth-first walk of segment 0 starting at bus 0. Handles multifunction devices
 * (header type bit 7) and PCI-PCI bridges (header type 1) with primary/secondary/
 * subordinate bus numbers. Only config reads are issued: enumeration never
 * writes config space, so it cannot disturb W1C status bits or BARs.
 *
 * Termination is guaranteed by hard bounds, whatever the hardware (or a fuzzer)
 * reports:
 *   - each bus number is walked at most once (256-bit visited map), so bridge
 *     loops and aliased secondary numbers cannot cause revisits,
 *   - recursion depth is capped at AX_PCI_MAX_DEPTH,
 *   - the device table holds AX_PCI_MAX_DEVS entries; extra devices are counted
 *     as dropped, not stored,
 *   - a bridge is followed only if current bus < secondary <= subordinate.
 *     Anything else is reported and skipped (this code does not renumber
 *     buses; firmware does).
 *
 * Known limits: segment 0 only; a multifunction host bridge at 00:00.x is
 * treated as ordinary functions on bus 0 (no extra root buses are inferred);
 * header_type is stored with the multifunction bit (0x80) masked off, so a
 * multifunction endpoint reads 0 here though the raw register reads 0x80; BAR fields of a NEW device are left zero here (pci_bar.c fills them); a rescan keeps the BARs of devices that are still there (same bus/dev/fn, vendor, device, class).
 */
#include <ax/types.h>
#include <ax/printk.h>
#include <ax/pci.h>
#include "pci_enum.h"

#ifndef AX_PCI_MAX_DEVS
#define AX_PCI_MAX_DEVS 64
#endif
#define AX_PCI_MAX_DEPTH 8

#define CFG_VENDOR      0x00
#define CFG_DEVICE      0x02
#define CFG_REVISION    0x08
#define CFG_CLASS       0x09   /* prog_if, subclass, class as one 24-bit field at 0x09 */
#define CFG_HEADER      0x0e
#define CFG_SUBSYS_VEN  0x2c
#define CFG_SUBSYS_ID   0x2e
#define CFG_IRQ_LINE    0x3c
#define CFG_IRQ_PIN     0x3d
#define CFG_PRIMARY     0x18
#define CFG_SECONDARY   0x19
#define CFG_SUBORDINATE 0x1a

static struct ax_pci_dev s_devs[AX_PCI_MAX_DEVS];
static int  s_count;
static int  s_dropped;
static u32  s_visited[8];   /* 256 buses */

static bool bus_seen(u8 bus)
{
	return (s_visited[bus >> 5] >> (bus & 31)) & 1;
}

static void bus_mark(u8 bus)
{
	s_visited[bus >> 5] |= 1u << (bus & 31);
}

static struct ax_pci_dev *add_dev(struct ax_pci_addr a, u16 vendor)
{
	struct ax_pci_dev *d;
	u32 cls;
	u8 hdr;

	if (s_count >= AX_PCI_MAX_DEVS) {
		s_dropped++;
		return NULL;
	}
	d = &s_devs[s_count++];
	*d = (struct ax_pci_dev){ 0 };

	hdr = ax_pci_read8(a, CFG_HEADER);
	cls = ax_pci_read32(a, CFG_REVISION);     /* class<<24 | subclass<<16 | prog_if<<8 | rev */

	d->addr        = a;
	d->vendor      = vendor;
	d->device      = ax_pci_read16(a, CFG_DEVICE);
	d->revision    = (u8)(cls & 0xff);
	d->class_code  = cls >> 8;
	d->header_type = hdr & 0x7f;              /* multifunction bit is not stored */

	if (d->header_type == 0) {
		d->subsys_vendor = ax_pci_read16(a, CFG_SUBSYS_VEN);
		d->subsys_device = ax_pci_read16(a, CFG_SUBSYS_ID);
	}
	if (d->header_type == 0 || d->header_type == 1) {
		d->irq_line = ax_pci_read8(a, CFG_IRQ_LINE);
		d->irq_pin  = ax_pci_read8(a, CFG_IRQ_PIN);
	}

	printk("pci %02x:%02x.%x %04x:%04x class %06x\n",
	       a.bus, a.dev, a.fn, d->vendor, d->device, d->class_code);
	return d;
}

static void scan_bus(u16 seg, u8 bus, int depth);

static void scan_bridge(struct ax_pci_dev *d, u8 depth)
{
	u8 prim = ax_pci_read8(d->addr, CFG_PRIMARY);
	u8 sec  = ax_pci_read8(d->addr, CFG_SECONDARY);
	u8 sub  = ax_pci_read8(d->addr, CFG_SUBORDINATE);

	d->secondary_bus = sec;
	if (sec == 0 || sec <= d->addr.bus || sec > sub) {
		printk("pci %02x:%02x.%x bridge bad bus numbers pri %u sec %u sub %u, not followed\n",
		       d->addr.bus, d->addr.dev, d->addr.fn, prim, sec, sub);
		return;
	}
	if (bus_seen(sec)) {
		printk("pci %02x:%02x.%x bridge secondary %u already walked, not followed\n",
		       d->addr.bus, d->addr.dev, d->addr.fn, sec);
		return;
	}
	if (depth + 1 >= AX_PCI_MAX_DEPTH) {
		printk("pci %02x:%02x.%x bridge depth limit %d, not followed\n",
		       d->addr.bus, d->addr.dev, d->addr.fn, AX_PCI_MAX_DEPTH);
		return;
	}
	scan_bus(d->addr.seg, sec, depth + 1);
}

static void scan_bus(u16 seg, u8 bus, int depth)
{
	int dev, fn;

	bus_mark(bus);
	for (dev = 0; dev < 32; dev++) {
		int nfn = 1;

		for (fn = 0; fn < nfn; fn++) {
			struct ax_pci_addr a = { seg, bus, (u8)dev, (u8)fn };
			struct ax_pci_dev *d;
			u16 vendor = ax_pci_read16(a, CFG_VENDOR);

			if (vendor == 0xffff)
				continue;   /* absent; fn0 absent also means no fn1..7 (nfn stays 1) */
			if (fn == 0 && (ax_pci_read8(a, CFG_HEADER) & 0x80))
				nfn = 8;

			d = add_dev(a, vendor);
			if (d && d->header_type == 1)
				scan_bridge(d, (u8)depth);
		}
	}
}

/* What ax_pci_init() probed and a rescan must not lose: bar[] (pci_bar.c fills it from sizing writes, which a
 * rescan, being read-only, must not repeat). Everything else in struct ax_pci_dev is re-read by add_dev(). */
struct keep {
	struct ax_pci_addr addr;
	u16 vendor, device;
	u32 class_code;
	struct ax_pci_bar bar[AX_PCI_NUM_BARS];
};
static struct keep s_keep[AX_PCI_MAX_DEVS];

static bool same_bdf(struct ax_pci_addr a, struct ax_pci_addr b)
{
	return a.seg == b.seg && a.bus == b.bus && a.dev == b.dev && a.fn == b.fn;
}

int ax_pci_enumerate(struct ax_pci_dev *out, int max)
{
	int i, j, k, n, nkeep = s_count;

	/* The rebuild below clears the table. Save the probed BARs first, so a later rescan (the boot selftest, a
	 * hotplug pass) does not turn every device's BARs back into NONE for the drivers that look them up. */
	for (i = 0; i < nkeep; i++) {
		s_keep[i].addr = s_devs[i].addr;
		s_keep[i].vendor = s_devs[i].vendor;
		s_keep[i].device = s_devs[i].device;
		s_keep[i].class_code = s_devs[i].class_code;
		for (k = 0; k < AX_PCI_NUM_BARS; k++)
			s_keep[i].bar[k] = s_devs[i].bar[k];
	}

	s_count = 0;
	s_dropped = 0;
	for (i = 0; i < 8; i++)
		s_visited[i] = 0;

	scan_bus(0, 0, 0);

	/* Carry over by bus/dev/fn, and only while it is still the same device (vendor, device, class): a different
	 * device that now sits at that address has other BARs. A new device keeps empty BARs (probe_bars fills them),
	 * a vanished one has no entry any more. */
	for (i = 0; i < s_count; i++) {
		for (j = 0; j < nkeep; j++) {
			if (!same_bdf(s_devs[i].addr, s_keep[j].addr) || s_devs[i].vendor != s_keep[j].vendor ||
			    s_devs[i].device != s_keep[j].device || s_devs[i].class_code != s_keep[j].class_code)
				continue;
			for (k = 0; k < AX_PCI_NUM_BARS; k++)
				s_devs[i].bar[k] = s_keep[j].bar[k];
			break;
		}
	}
	if (s_dropped)
		printk("pci: table full (%d), %d devices dropped\n", AX_PCI_MAX_DEVS, s_dropped);

	n = s_count;
	if (out && max > 0) {
		if (n < max)
			max = n;
		for (i = 0; i < max; i++)
			out[i] = s_devs[i];
	}
	return n;
}

const struct ax_pci_dev *ax_pci_find(u16 vendor, u16 device, int nth)
{
	int i;

	if (nth < 0)
		return NULL;
	for (i = 0; i < s_count; i++) {
		if (s_devs[i].vendor == vendor && s_devs[i].device == device && nth-- == 0)
			return &s_devs[i];
	}
	return NULL;
}

const struct ax_pci_dev *ax_pci_find_class(u32 class_code, u32 mask, int nth)
{
	int i;

	if (nth < 0)
		return NULL;
	for (i = 0; i < s_count; i++) {
		if ((s_devs[i].class_code & mask) == (class_code & mask) && nth-- == 0)
			return &s_devs[i];
	}
	return NULL;
}

struct ax_pci_dev *ax_pci_table(int *count)
{
	if (count)
		*count = s_count;
	return s_devs;
}
