/* SPDX-License-Identifier: MIT */
/* MOCK test of ax_pci_enable/ax_pci_disable (pci_access.c) on W08's fake bus. Owner: L01-W02. */
/* AXSRC: kernel/drivers/pci/pci_access.c */
#include "fbtest.h"
#include "fakebus.h"
#include <ax/pci_ids.h>

int main(void)
{
	FBT_BEGIN("ax_pci_enable / ax_pci_disable");
	struct fakebus *fb = fb_new();
	struct fb_dev *dev = fb_add_dev(fb, 0, 0, 5, 0, 0x1af4, 0x1042, 0x010000, 0);
	struct ax_pci_dev pd = { .addr = { 0, 0, 5, 0 } };
	struct ax_pci_ops ops = fb_ops_legacy(fb);
	ax_pci_set_ops(&ops);

	/* Status has W1C bits set; Command has a bit we must preserve (bit 10, INTx disable) */
	fb_poke(dev, 0x06, 2, 0x8110);
	fb_poke(dev, 0x04, 2, 0x0400);
	fb_stats_reset(fb);

	CHECK_EQ(ax_pci_enable(&pd, AX_PCI_CMD_MEM | AX_PCI_CMD_MASTER), 0);
	CHECK_EQ(fb_peek(dev, 0x04, 2), 0x0406u);          /* set, bit 10 kept */
	CHECK_EQ(fb->writes_w[2], 1);
	CHECK_EQ(fb->writes_w[4] + fb->writes_w[1], 0);    /* never a 32-bit or 8-bit write */
	CHECK_EQ(fb->w1c_cleared, 0);
	CHECK_EQ(fb_peek(dev, 0x06, 2), 0x8110u);          /* Status untouched */

	CHECK_EQ(ax_pci_enable(&pd, AX_PCI_CMD_IO), 0);
	CHECK_EQ(fb_peek(dev, 0x04, 2), 0x0407u);
	CHECK_EQ(ax_pci_disable(&pd, AX_PCI_CMD_MASTER), 0);
	CHECK_EQ(fb_peek(dev, 0x04, 2), 0x0403u);
	CHECK_EQ(ax_pci_disable(&pd, AX_PCI_CMD_IO | AX_PCI_CMD_MEM), 0);
	CHECK_EQ(fb_peek(dev, 0x04, 2), 0x0400u);
	CHECK_EQ(fb->w1c_cleared, 0);
	CHECK_EQ(fb_peek(dev, 0x06, 2), 0x8110u);

	/* already-set bits: success, no write needed */
	fb_stats_reset(fb);
	CHECK_EQ(ax_pci_disable(&pd, AX_PCI_CMD_MEM), 0);
	CHECK_EQ(fb->writes, 0);

	/* reserved / empty bits rejected before any bus access */
	fb_stats_reset(fb);
	CHECK_EQ(ax_pci_enable(&pd, 0x0008), -1);          /* special cycles */
	CHECK_EQ(ax_pci_enable(&pd, 0x0400), -1);
	CHECK_EQ(ax_pci_enable(&pd, AX_PCI_CMD_IO | 0x0100), -1);
	CHECK_EQ(ax_pci_disable(&pd, 0x8000), -1);
	CHECK_EQ(ax_pci_enable(&pd, 0), -1);
	CHECK_EQ(ax_pci_enable(0, AX_PCI_CMD_IO), -1);
	CHECK_EQ(fb->reads + fb->writes, 0);
	CHECK_EQ(fb_peek(dev, 0x04, 2), 0x0400u);

	/* read-back mismatch: bus master bit stuck at 0 (not writable) */
	fb_set_wmask(dev, 0x04, 1, 0x03);
	CHECK_EQ(ax_pci_enable(&pd, AX_PCI_CMD_MASTER), -1);
	CHECK_EQ(ax_pci_enable(&pd, AX_PCI_CMD_MEM), 0);   /* writable bits still work */
	CHECK_EQ(fb_peek(dev, 0x04, 2) & 0x7, 0x2u);
	/* disable that cannot clear: bit stuck at 1 */
	fb_poke(dev, 0x04, 2, 0x0403);
	fb_set_wmask(dev, 0x04, 1, 0x02);                  /* IO bit read-only, stays 1 */
	CHECK_EQ(ax_pci_disable(&pd, AX_PCI_CMD_IO), -1);
	CHECK_EQ(fb->w1c_cleared, 0);

	/* absent device */
	struct ax_pci_dev gone = { .addr = { 0, 0, 9, 0 } };
	fb_stats_reset(fb);
	CHECK_EQ(ax_pci_enable(&gone, AX_PCI_CMD_MEM), -1);
	CHECK_EQ(ax_pci_disable(&gone, AX_PCI_CMD_MEM), -1);
	CHECK_EQ(fb->writes, 0);
	/* device that vanishes between the two reads is also -1 */
	fb_remove(fb, dev);
	CHECK_EQ(ax_pci_enable(&pd, AX_PCI_CMD_MEM), -1);

	fb_free(fb);
	return FBT_END();
}
