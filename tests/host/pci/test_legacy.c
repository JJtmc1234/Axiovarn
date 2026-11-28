/* SPDX-License-Identifier: MIT */
/* MOCK test of pci_access.c + pci_legacy.c over W08's fake bus port layer (0xCF8/0xCFC). Owner: L01-W02. */
/* AXSRC: kernel/drivers/pci/pci_access.c kernel/drivers/pci/pci_legacy.c */
/* AXFLAGS: -DAX_PCI_LEGACY_MOCK_PORTS */
#include "fbtest.h"
#include "fakebus.h"
#include "fakebus_ports.h"
#include "../../../kernel/drivers/pci/pci_legacy.h"

static struct ax_pci_addr A(u8 b, u8 d, u8 f) { struct ax_pci_addr a = { 0, b, d, f }; return a; }

int main(void)
{
	FBT_BEGIN("legacy backend (pci_legacy.c)");
	struct ax_pci_addr d = A(0, 3, 0), absent = A(0, 4, 0);

	/* no backend registered: absent-device semantics */
	CHECK_EQ(ax_pci_read32(d, 0), 0xFFFFFFFFu);
	CHECK_EQ(ax_pci_read16(d, 0), 0xFFFFu);
	CHECK_EQ(ax_pci_read8(d, 0), 0xFFu);
	ax_pci_write32(d, 0, 1);

	struct fakebus *fb = fb_new();
	struct fb_dev *dev = fb_add_dev(fb, 0, 0, 3, 0, 0x8086, 0x29c0, 0x060000, 0);
	CHECK(dev != NULL);
	fb_ports_attach(fb);
	ax_pci_legacy_register();

	CHECK_EQ(ax_pci_read32(d, 0), 0x29C08086u);
	CHECK_EQ(ax_pci_read16(d, 0), 0x8086u);
	CHECK_EQ(ax_pci_read16(d, 2), 0x29C0u);
	CHECK_EQ(ax_pci_read8(d, 3), 0x29u);

	/* absent device: bus answers all-ones; correct width per read */
	CHECK_EQ(ax_pci_read8(absent, 0), 0xFFu);
	CHECK_EQ(ax_pci_read16(absent, 2), 0xFFFFu);
	CHECK_EQ(ax_pci_read32(absent, 0), 0xFFFFFFFFu);
	CHECK_EQ(ax_pci_read8(absent, 0xFF), 0xFFu);

	/* address encoding and true width: one CF8 write + one data read */
	fb_stats_reset(fb);
	unsigned p0 = fb_ports_count();
	(void)ax_pci_read16(d, 0x06);
	CHECK_EQ(fb_ports_count() - p0, 2);
	CHECK_EQ(fb_ports_cf8(), 0x80000000u | (3u << 11) | 0x04u);
	CHECK_EQ(fb->reads_w[2], 1);
	CHECK_EQ(fb->reads_w[1] + fb->reads_w[4], 0);

	/* Status W1C: set bits 15 and 4 via backdoor, 16-bit write of 0x8000 clears bit 15 only,
	 * one 2-byte write on the bus and NO read at all (no read-modify-write) */
	fb_poke(dev, 0x06, 2, 0x8010);
	fb_stats_reset(fb);
	ax_pci_write16(d, 0x06, 0x8000);
	CHECK_EQ(fb->writes_w[2], 1);
	CHECK_EQ(fb->reads, 0);
	CHECK_EQ(fb->writes, 1);
	CHECK_EQ(fb_peek(dev, 0x06, 2) & 0x8000, 0);
	CHECK_EQ(fb_peek(dev, 0x06, 2) & 0x0010, 0x10);

	/* 8-bit write is one byte write at 0xCFC+(off&3); neighbouring bytes untouched */
	fb_poke(dev, 0x04, 4, 0x00000000);
	fb_stats_reset(fb);
	ax_pci_write8(d, 0x04, 0x07);
	CHECK_EQ(fb->writes_w[1], 1);
	CHECK_EQ(fb->reads, 0);
	CHECK_EQ(fb_peek(dev, 0x04, 1), 0x07u);
	CHECK_EQ(fb_peek(dev, 0x05, 1), 0u);
	fb_set_wmask(dev, 0x0F, 1, 0xFF);          /* make the top byte of a dword writable: port 0xCFF */
	ax_pci_write8(d, 0x0F, 0x5A);
	CHECK_EQ(fb_peek(dev, 0x0F, 1), 0x5Au);

	/* rejected accesses: no port traffic at all, absent-device values */
	unsigned pc = fb_ports_count();
	CHECK_EQ(ax_pci_read32(d, 0x100), 0xFFFFFFFFu);
	CHECK_EQ(ax_pci_read8(d, 256), 0xFFu);
	CHECK_EQ(ax_pci_read16(d, 1), 0xFFFFu);       /* misaligned */
	CHECK_EQ(ax_pci_read32(d, 2), 0xFFFFFFFFu);
	ax_pci_write32(d, 0x101, 0);
	ax_pci_write16(d, 0x100, 0);
	struct ax_pci_addr bad1 = { 0, 0, 32, 0 }, bad2 = { 0, 0, 3, 8 }, bad3 = { 1, 0, 3, 0 };
	CHECK_EQ(ax_pci_read32(bad1, 0), 0xFFFFFFFFu);
	CHECK_EQ(ax_pci_read32(bad2, 0), 0xFFFFFFFFu);
	CHECK_EQ(ax_pci_read32(bad3, 0), 0xFFFFFFFFu);
	CHECK_EQ(fb_ports_count(), pc);

	/* the port layer's own protocol checks must not have fired during the whole test */
	CHECK_EQ(fb_ports_bad(), 0);

	/* last valid offsets */
	CHECK_EQ(ax_pci_read8(d, 255), fb_peek(dev, 255, 1));
	CHECK_EQ(ax_pci_read32(d, 252), fb_peek(dev, 252, 4));

	/* set_ops(NULL) falls back to absent semantics */
	ax_pci_set_ops(0);
	CHECK_EQ(ax_pci_read32(d, 0), 0xFFFFFFFFu);

	fb_free(fb);
	return FBT_END();
}
