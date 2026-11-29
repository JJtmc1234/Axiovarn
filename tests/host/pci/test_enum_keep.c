// SPDX-License-Identifier: MIT
/* MOCK test: ax_pci_enumerate() keeps the BARs that ax_pci_probe_bars() put in the kernel table (fake PCI bus,
 * not hardware). Regression: the boot selftest rescanned and every driver then saw BAR0 type NONE.
 * All values are made up. */
/* AXSRC: kernel/drivers/pci/pci_enum.c kernel/drivers/pci/pci_bar.c kernel/drivers/pci/pci_access.c */
#include <stdarg.h>
#include <stdio.h>
#include "fbtest.h"
#include "fakebus.h"

void printk(const char *fmt, ...) { (void)fmt; }
void *ax_mmio_map(uint64_t phys, size_t len) { (void)phys; (void)len; return NULL; }

struct ax_pci_dev *ax_pci_table(int *count);

static void probe_all(void)
{
	int n, i;
	struct ax_pci_dev *t = ax_pci_table(&n);

	for (i = 0; i < n; i++)
		CHECK(ax_pci_probe_bars(&t[i]) >= 0);
}

static const struct ax_pci_dev *at(u8 bus, u8 dev, u8 fn)
{
	int n, i;
	struct ax_pci_dev *t = ax_pci_table(&n);

	for (i = 0; i < n; i++)
		if (t[i].addr.bus == bus && t[i].addr.dev == dev && t[i].addr.fn == fn)
			return &t[i];
	return NULL;
}

int main(void)
{
	FBT_BEGIN("pci_enum rescan keeps BARs");
	struct ax_pci_ops ops;
	struct fakebus *fb = fb_new();
	struct fb_dev *a, *b, *c;
	const struct ax_pci_dev *d;
	static struct ax_pci_dev out[AX_PCI_MAX_DEVS];

	fb_add_host_bridge(fb, 0, 0, 0, 0, 0x8086, 0x29c0);
	a = fb_add_dev(fb, 0, 0, 2, 0, 0x1b36, 0x000d, 0x0c0330, 0);   /* mem64 BAR0 like an xHCI */
	fb_set_bar(a, 0, FB_BAR_MEM64, 0x4000, 0);
	fb_preassign_bar(a, 0, 0x380000000000ull);
	b = fb_add_dev(fb, 0, 0, 3, 0, 0x1af4, 0x1042, 0x010000, 0);
	fb_set_bar(b, 0, FB_BAR_MEM32, 0x1000, 0);
	fb_preassign_bar(b, 0, 0xfe000000u);
	fb_set_bar(b, 1, FB_BAR_IO, 0x80, 0);
	fb_preassign_bar(b, 1, 0xc000u);
	ops = fb_ops(fb);
	ax_pci_set_ops(&ops);

	/* init: enumerate, then probe */
	CHECK_EQ(ax_pci_enumerate(NULL, 0), 3);
	probe_all();
	d = at(0, 2, 0);
	CHECK(d && d->bar[0].type == AX_PCI_BAR_MEM64 && d->bar[0].size == 0x4000 && d->bar[0].base == 0x380000000000ull);
	d = at(0, 3, 0);
	CHECK(d && d->bar[0].type == AX_PCI_BAR_MEM32 && d->bar[0].base == 0xfe000000u);
	CHECK(d && d->bar[1].type == AX_PCI_BAR_IO && d->bar[1].size == 0x80);

	/* rescan with nothing changed: BARs are still there, and the rescan wrote no config space */
	fb_stats_reset(fb);
	CHECK_EQ(ax_pci_enumerate(out, AX_PCI_MAX_DEVS), 3);
	CHECK_EQ(fb->writes, 0);
	d = at(0, 2, 0);
	CHECK(d && d->bar[0].type == AX_PCI_BAR_MEM64 && d->bar[0].size == 0x4000 && d->bar[0].base == 0x380000000000ull);
	d = at(0, 3, 0);
	CHECK(d && d->bar[0].type == AX_PCI_BAR_MEM32 && d->bar[0].size == 0x1000 && d->bar[0].base == 0xfe000000u);
	CHECK(d && d->bar[1].type == AX_PCI_BAR_IO && d->bar[1].size == 0x80 && d->bar[1].base == 0xc000u);
	CHECK(ax_pci_find_class(0x0c0330, 0xffffff, 0) && ax_pci_find_class(0x0c0330, 0xffffff, 0)->bar[0].type == AX_PCI_BAR_MEM64);
	CHECK(out[1].bar[0].type == AX_PCI_BAR_MEM64);   /* the copy handed to the caller carries them too */

	/* a device that is new in the rescan has empty BARs; the others keep theirs */
	c = fb_add_dev(fb, 0, 0, 1, 0, 0x1234, 0x0001, 0x020000, 0);   /* sorts BEFORE the others: indexes shift */
	fb_set_bar(c, 0, FB_BAR_MEM32, 0x2000, 0);
	fb_preassign_bar(c, 0, 0xfd000000u);
	CHECK_EQ(ax_pci_enumerate(NULL, 0), 4);
	d = at(0, 1, 0);
	CHECK(d && d->bar[0].type == AX_PCI_BAR_NONE && d->bar[0].size == 0 && d->bar[0].base == 0);
	d = at(0, 2, 0);
	CHECK(d && d->bar[0].type == AX_PCI_BAR_MEM64 && d->bar[0].base == 0x380000000000ull);
	d = at(0, 3, 0);
	CHECK(d && d->bar[0].type == AX_PCI_BAR_MEM32 && d->bar[0].base == 0xfe000000u);
	CHECK(d && d->bar[1].type == AX_PCI_BAR_IO && d->bar[1].base == 0xc000u);
	probe_all();                                      /* probing the newcomer fills it */
	d = at(0, 1, 0);
	CHECK(d && d->bar[0].type == AX_PCI_BAR_MEM32 && d->bar[0].base == 0xfd000000u);

	/* a device that vanished is gone, the ones after it keep their own BARs (not the vanished one's) */
	fb_remove(fb, c);
	CHECK_EQ(ax_pci_enumerate(NULL, 0), 3);
	CHECK(at(0, 1, 0) == NULL);
	d = at(0, 2, 0);
	CHECK(d && d->bar[0].type == AX_PCI_BAR_MEM64 && d->bar[0].size == 0x4000);
	d = at(0, 3, 0);
	CHECK(d && d->bar[0].type == AX_PCI_BAR_MEM32 && d->bar[0].size == 0x1000 && d->bar[1].type == AX_PCI_BAR_IO);
	CHECK(ax_pci_find(0x1234, 0x0001, 0) == NULL);

	/* a different device at the same bus/dev/fn does not inherit the old BARs */
	fb_remove(fb, a);
	a = fb_add_dev(fb, 0, 0, 2, 0, 0x1af4, 0x1000, 0x020000, 0);
	CHECK_EQ(ax_pci_enumerate(NULL, 0), 3);
	d = at(0, 2, 0);
	CHECK(d && d->device == 0x1000 && d->bar[0].type == AX_PCI_BAR_NONE && d->bar[0].size == 0);

	/* two functions of one device have their own BARs (matching must include the function number) */
	{
		struct fb_dev *f0 = fb_add_dev(fb, 0, 0, 5, 0, 0x1234, 0x0100, 0x020000, 0);
		struct fb_dev *f1 = fb_add_dev(fb, 0, 0, 5, 1, 0x1234, 0x0100, 0x020000, 0);   /* same ids, other BAR */

		fb_set_multifunction(f0);
		fb_set_bar(f0, 0, FB_BAR_MEM32, 0x1000, 0);
		fb_preassign_bar(f0, 0, 0xfc000000u);
		fb_set_bar(f1, 0, FB_BAR_MEM32, 0x2000, 0);
		fb_preassign_bar(f1, 0, 0xfc100000u);
		(void)ax_pci_enumerate(NULL, 0);
		probe_all();
		(void)ax_pci_enumerate(NULL, 0);
		d = at(0, 5, 0);
		CHECK(d && d->bar[0].size == 0x1000 && d->bar[0].base == 0xfc000000u);
		d = at(0, 5, 1);
		CHECK(d && d->bar[0].size == 0x2000 && d->bar[0].base == 0xfc100000u);
	}

	fb_free(fb);
	return FBT_END();
}
