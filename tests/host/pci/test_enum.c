// SPDX-License-Identifier: MIT
/* MOCK test of pci_enum.c on the fake PCI bus model (owner L01-W04). Not hardware. */
/* AXSRC: kernel/drivers/pci/pci_enum.c kernel/drivers/pci/pci_access.c */
#include <stdarg.h>
#include <stdio.h>
#include "fbtest.h"
#include "fakebus.h"

void printk(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
}

static struct ax_pci_dev out[AX_PCI_MAX_DEVS];

static int enum_on(struct fakebus *fb)
{
	struct ax_pci_ops ops = fb_ops(fb);

	ax_pci_set_ops(&ops);
	fb_stats_reset(fb);
	return ax_pci_enumerate(out, AX_PCI_MAX_DEVS);
}

int main(void)
{
	FBT_BEGIN("pci_enum");
	struct fakebus *fb;
	struct fb_dev *d;
	int n, i;

	/* flat bus, multifunction device, fn1 without fn0 is invisible */
	fb = fb_new();
	fb_add_host_bridge(fb, 0, 0, 0, 0, 0x8086, 0x29c0);
	fb_add_dev(fb, 0, 0, 1, 0, 0x1af4, 0x1042, 0x010000, 1);
	d = fb_add_dev(fb, 0, 0, 2, 0, 0x1234, 0x0001, 0x030000, 0);
	fb_set_multifunction(d);
	fb_add_dev(fb, 0, 0, 2, 3, 0x1234, 0x0002, 0x038000, 0);
	fb_add_dev(fb, 0, 0, 4, 1, 0xdead, 0x0001, 0x020000, 0);
	n = enum_on(fb);
	CHECK_EQ(n, 4);
	CHECK(ax_pci_find(0x1af4, 0x1042, 0) != NULL);
	CHECK(ax_pci_find(0x1af4, 0x1042, 1) == NULL);
	CHECK(ax_pci_find(0xdead, 1, 0) == NULL);
	CHECK(ax_pci_find_class(0x030000, 0xff0000, 1) && ax_pci_find_class(0x030000, 0xff0000, 1)->device == 2);
	CHECK_EQ(out[0].class_code, 0x060000);
	CHECK_EQ(out[1].revision, 1);
	CHECK_EQ(out[2].header_type, 0);              /* MF bit not stored */
	CHECK_EQ(fb->writes, 0);                      /* enumeration never writes config space */
	CHECK_EQ(fb->bad_access, 0);
	CHECK_EQ(fb->unrouted, 0);
	CHECK(fb->reads_w[1] > 0 && fb->reads_w[2] > 0 && fb->reads_w[4] > 0);
	fb_free(fb);

	/* preconfigured bridge to bus 1, nested bridge to bus 2 */
	fb = fb_new();
	fb_add_host_bridge(fb, 0, 0, 0, 0, 0x8086, 0x29c0);
	fb_add_bridge(fb, 0, 0, 1, 0, 0x8086, 0x244e, 1, 2, 1);
	fb_add_bridge(fb, 0, 1, 0, 0, 0x8086, 0x244e, 2, 2, 1);
	fb_add_dev(fb, 0, 1, 1, 0, 0x1111, 0x1111, 0x020000, 0);
	fb_add_dev(fb, 0, 2, 0, 0, 0x1af4, 0x1042, 0x010000, 0);
	n = enum_on(fb);
	CHECK_EQ(n, 5);
	CHECK(ax_pci_find(0x1af4, 0x1042, 0) && ax_pci_find(0x1af4, 0x1042, 0)->addr.bus == 2);
	CHECK_EQ(fb->unrouted, 0);
	CHECK_EQ(out[1].secondary_bus, 1);
	fb_free(fb);

	/* unnumbered bridge: found, but nothing behind it is scanned (and no unrouted access) */
	fb = fb_new();
	fb_add_host_bridge(fb, 0, 0, 0, 0, 0x8086, 0x29c0);
	fb_add_bridge(fb, 0, 0, 1, 0, 0x8086, 0x244e, 1, 1, 0);
	fb_add_dev(fb, 0, 1, 0, 0, 0x1af4, 0x1042, 0x010000, 0);
	n = enum_on(fb);
	CHECK_EQ(n, 2);
	CHECK(ax_pci_find(0x1af4, 0x1042, 0) == NULL);
	CHECK_EQ(fb->unrouted, 0);
	fb_free(fb);

	/* malformed numbering: sec <= bus (self loop), sec > sub, two bridges sharing a secondary */
	fb = fb_new();
	fb_add_bridge(fb, 0, 0, 1, 0, 0x8086, 0x244e, 1, 3, 1);
	fb_add_bridge(fb, 0, 1, 0, 0, 0x8086, 0x244e, 1, 1, 1);     /* self loop on bus 1 */
	fb_add_bridge(fb, 0, 1, 1, 0, 0x8086, 0x244e, 3, 2, 1);     /* sec > sub */
	fb_add_bridge(fb, 0, 0, 2, 0, 0x8086, 0x244e, 1, 1, 1);     /* aliases bus 1 */
	fb_add_dev(fb, 0, 1, 2, 0, 0x7777, 0x7777, 0x020000, 0);
	n = enum_on(fb);
	CHECK_EQ(n, 5);                                              /* 2 on bus0 + 3 on bus1, each once */
	fb_free(fb);

	/* depth cap: chain of 12 bridges, each one level deeper; walk must stop, not recurse forever */
	fb = fb_new();
	for (i = 0; i < 12; i++)
		fb_add_bridge(fb, 0, i, 0, 0, 0x8086, 0x244e, i + 1, 12, 1);
	fb_add_dev(fb, 0, 12, 0, 0, 0x9999, 0x9999, 0x020000, 0);
	n = enum_on(fb);
	CHECK(n >= 1 && n < 12);
	CHECK(ax_pci_find(0x9999, 0x9999, 0) == NULL);
	CHECK_EQ(fb->writes, 0);
	fb_free(fb);

	/* overflow: fill every slot/function, table caps at AX_PCI_MAX_DEVS, no overrun */
	fb = fb_new();
	int added = 0;
	for (i = 0; i < 32; i++) {
		int f;

		d = fb_add_dev(fb, 0, 0, i, 0, 0x100 + i, 0, 0, 0);
		if (!d)
			break;
		added++;
		fb_set_multifunction(d);
		for (f = 1; f < 8; f++) {
			if (!fb_add_dev(fb, 0, 0, i, f, 0x100 + i, f, 0, 0))
				break;
			added++;
		}
	}
	n = enum_on(fb);
	CHECK_EQ(n, added < AX_PCI_MAX_DEVS ? added : AX_PCI_MAX_DEVS);
	CHECK_EQ(ax_pci_enumerate(NULL, 0), n);
	fb_free(fb);

	return FBT_END();
}
