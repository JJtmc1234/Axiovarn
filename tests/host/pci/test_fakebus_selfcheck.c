/* SPDX-License-Identifier: MIT */
/* MOCK: independent checks that the fake bus model itself is right, so a broken model is caught.
 * Expected values are written out by hand from the PCI spec, not computed with the model's own code. */
#include "fbtest.h"
#include "fakebus.h"

static struct ax_pci_addr A(u8 b, u8 d, u8 f) { struct ax_pci_addr a = { 0, b, d, f }; return a; }

static void status_w1c(void)
{
	struct fakebus *fb = fb_new();
	struct ax_pci_ops o = fb_ops(fb);
	struct fb_dev *d = fb_add_dev(fb, 0, 0, 1, 0, 0x1234, 0x5678, 0x020000, 0);
	struct ax_pci_addr a = A(0, 1, 0);
	/* each W1C bit (8, 11..15) individually: writing 1 clears it, others stay */
	static const unsigned bits[] = { 8, 11, 12, 13, 14, 15 };
	for (unsigned i = 0; i < 6; i++) {
		uint16_t m = (uint16_t)(1u << bits[i]);
		fb_poke(d, 6, 2, 0xF900 | 0x0010);                  /* all W1C bits set + cap bit */
		o.write(o.ctx, a, 6, 2, m);
		CHECK_EQ(fb_peek(d, 6, 2), (0xF900 | 0x0010) & ~m);
	}
	/* writing zero keeps everything */
	fb_poke(d, 6, 2, 0xF910);
	o.write(o.ctx, a, 6, 2, 0);
	CHECK_EQ(fb_peek(d, 6, 2), 0xF910u);
	/* read-only status bits never change by writing 1 */
	fb_poke(d, 6, 2, 0x0000);
	o.write(o.ctx, a, 6, 2, 0x06FF);
	CHECK_EQ(fb_peek(d, 6, 2), 0x0000u);
	/* byte-wide writes at 0x06 / 0x07 */
	fb_poke(d, 6, 2, 0xF900);
	o.write(o.ctx, a, 7, 1, 0x80);
	CHECK_EQ(fb_peek(d, 6, 2), 0x7900u);
	o.write(o.ctx, a, 6, 1, 0xFF);                         /* byte 0x06 holds status bits 0-7: none are W1C */
	CHECK_EQ(fb_peek(d, 6, 2), 0x7900u);

	/* a 32-bit write at 0x04 that carries ones in the Status half clears those bits: this is the
	 * hazard backends must avoid. The model must show it, and w1c_cleared must count it. */
	fb_poke(d, 6, 2, 0xF900);
	fb_stats_reset(fb);
	o.write(o.ctx, a, 4, 4, 0x0000FFFFu | 0xC1000000u);    /* cmd 0xFFFF, status 0xC100 */
	CHECK_EQ(fb_peek(d, 6, 2), 0x3800u);
	CHECK_EQ(fb->w1c_cleared, 3u);
	/* the right way: 16-bit write to Command only; Status untouched, counter stays 0 */
	fb_poke(d, 6, 2, 0xF900);
	fb_stats_reset(fb);
	o.write(o.ctx, a, 4, 2, 0x0007);
	CHECK_EQ(fb_peek(d, 6, 2), 0xF900u);
	CHECK_EQ(fb->w1c_cleared, 0u);
	CHECK_EQ(fb_peek(d, 4, 2), 0x0007u);
	/* 32-bit write with zero Status half also leaves it alone */
	fb_stats_reset(fb);
	o.write(o.ctx, a, 4, 4, 0x00000003u);
	CHECK_EQ(fb_peek(d, 6, 2), 0xF900u);
	CHECK_EQ(fb->w1c_cleared, 0u);
	fb_free(fb);
}

static void bar_sizing(void)
{
	struct fakebus *fb = fb_new();
	struct ax_pci_ops o = fb_ops(fb);
	struct fb_dev *d = fb_add_dev(fb, 0, 0, 2, 0, 1, 2, 0x020000, 0);
	struct ax_pci_addr a = A(0, 2, 0);
	/* mem32 sizes 16 B .. 2 GiB: all-ones read-back is -size | flags (hand-written for 3 points) */
	fb_set_bar(d, 0, FB_BAR_MEM32, 16, 0);
	o.write(o.ctx, a, 0x10, 4, 0xFFFFFFFFu);
	CHECK_EQ(o.read(o.ctx, a, 0x10, 4), 0xFFFFFFF0u);
	fb_set_bar(d, 0, FB_BAR_MEM32, 4096, 1);
	o.write(o.ctx, a, 0x10, 4, 0xFFFFFFFFu);
	CHECK_EQ(o.read(o.ctx, a, 0x10, 4), 0xFFFFF008u);
	fb_set_bar(d, 0, FB_BAR_MEM32, 0x80000000u, 0);
	o.write(o.ctx, a, 0x10, 4, 0xFFFFFFFFu);
	CHECK_EQ(o.read(o.ctx, a, 0x10, 4), 0x80000000u);
	/* io: 4 B and 256 B, bit 0 set, bit 1 reserved zero */
	fb_set_bar(d, 1, FB_BAR_IO, 4, 0);
	o.write(o.ctx, a, 0x14, 4, 0xFFFFFFFFu);
	CHECK_EQ(o.read(o.ctx, a, 0x14, 4), 0xFFFFFFFDu);
	fb_set_bar(d, 1, FB_BAR_IO, 256, 0);
	o.write(o.ctx, a, 0x14, 4, 0xFFFFFFFFu);
	CHECK_EQ(o.read(o.ctx, a, 0x14, 4), 0xFFFFFF01u);
	/* mem64 1 MiB prefetchable: low 0xFFF00000|0xC, high all ones; 8 GiB: low 0|0xC, high 0xFFFFFFFE */
	fb_set_bar(d, 2, FB_BAR_MEM64, 1u << 20, 1);
	o.write(o.ctx, a, 0x18, 4, 0xFFFFFFFFu);
	o.write(o.ctx, a, 0x1C, 4, 0xFFFFFFFFu);
	CHECK_EQ(o.read(o.ctx, a, 0x18, 4), 0xFFF0000Cu);
	CHECK_EQ(o.read(o.ctx, a, 0x1C, 4), 0xFFFFFFFFu);
	fb_set_bar(d, 2, FB_BAR_MEM64, 8ull << 30, 1);
	o.write(o.ctx, a, 0x18, 4, 0xFFFFFFFFu);
	o.write(o.ctx, a, 0x1C, 4, 0xFFFFFFFFu);
	CHECK_EQ(o.read(o.ctx, a, 0x18, 4), 0x0000000Cu);
	CHECK_EQ(o.read(o.ctx, a, 0x1C, 4), 0xFFFFFFFEu);
	/* unimplemented BAR reads 0 and stays 0 */
	o.write(o.ctx, a, 0x20, 4, 0xFFFFFFFFu);
	CHECK_EQ(o.read(o.ctx, a, 0x20, 4), 0u);
	/* restoring the original value works */
	fb_set_bar(d, 0, FB_BAR_MEM32, 0x1000, 0);
	fb_preassign_bar(d, 0, 0xFEBC0000u);
	o.write(o.ctx, a, 0x10, 4, 0xFFFFFFFFu);
	o.write(o.ctx, a, 0x10, 4, 0xFEBC0000u);
	CHECK_EQ(o.read(o.ctx, a, 0x10, 4), 0xFEBC0000u);
	/* bridges only have two BARs */
	struct fb_dev *b = fb_add_bridge(fb, 0, 0, 3, 0, 1, 2, 0, 0, 0);
	CHECK(fb_set_bar(b, 2, FB_BAR_MEM32, 4096, 0) < 0);
	CHECK(fb_set_bar(b, 1, FB_BAR_MEM64, 4096, 0) < 0);
	fb_free(fb);
}

static void routing(void)
{
	struct fakebus *fb = fb_new();
	struct ax_pci_ops o = fb_ops(fb);
	fb_add_bridge(fb, 0, 0, 1, 0, 1, 1, 1, 4, 1);          /* 00:01.0 -> buses 1..4 */
	fb_add_bridge(fb, 0, 1, 0, 0, 1, 2, 2, 2, 1);          /* 01:00.0 -> bus 2 */
	fb_add_bridge(fb, 0, 1, 1, 0, 1, 3, 3, 4, 1);          /* 01:01.0 -> buses 3..4 */
	fb_add_dev(fb, 0, 2, 0, 0, 0xA, 0xB, 0, 0);
	fb_add_dev(fb, 0, 3, 0, 0, 0xC, 0xD, 0, 0);
	fb_add_dev(fb, 0, 4, 0, 0, 0xE, 0xF, 0, 0);
	CHECK_EQ(o.read(o.ctx, A(2, 0, 0), 0, 4), 0x000B000Au);
	CHECK_EQ(o.read(o.ctx, A(3, 0, 0), 0, 4), 0x000D000Cu);
	CHECK_EQ(o.read(o.ctx, A(4, 0, 0), 0, 4), 0x000F000Eu);
	CHECK_EQ(o.read(o.ctx, A(5, 0, 0), 0, 4), 0xFFFFFFFFu);      /* outside every range */
	/* shrinking the root bridge's subordinate cuts off bus 4 and bus 3 but not bus 2 */
	o.write(o.ctx, A(0, 1, 0), 0x1A, 1, 2);
	CHECK_EQ(o.read(o.ctx, A(2, 0, 0), 0, 4), 0x000B000Au);
	CHECK_EQ(o.read(o.ctx, A(3, 0, 0), 0, 4), 0xFFFFFFFFu);
	CHECK_EQ(o.read(o.ctx, A(4, 0, 0), 0, 4), 0xFFFFFFFFu);
	/* clearing a secondary to 0 disables the bridge */
	o.write(o.ctx, A(0, 1, 0), 0x19, 1, 0);
	CHECK_EQ(o.read(o.ctx, A(2, 0, 0), 0, 4), 0xFFFFFFFFu);
	/* a malformed bridge pointing at its own bus must terminate and not route */
	fb_add_bridge(fb, 0, 7, 0, 0, 1, 9, 7, 7, 1);
	fb_add_dev(fb, 0, 7, 1, 0, 1, 1, 0, 0);
	CHECK_EQ(o.read(o.ctx, A(7, 1, 0), 0, 4), 0xFFFFFFFFu);
	/* segments are separate */
	fb_set_routing(fb, 0);
	CHECK_EQ(o.read(o.ctx, A(2, 0, 0), 0, 4), 0x000B000Au);
	struct ax_pci_addr s1 = { 1, 0, 1, 0 };
	CHECK_EQ(o.read(o.ctx, s1, 0, 4), 0xFFFFFFFFu);
	fb_free(fb);
}

static void shape(void)
{
	struct fakebus *fb = fb_new();
	struct ax_pci_ops o = fb_ops(fb), lo = fb_ops_legacy(fb);
	struct fb_dev *d = fb_add_dev(fb, 0, 0, 0, 0, 0x1111, 0x2222, 0, 0);
	fb_set_pcie(d);
	CHECK_EQ(lo.read(lo.ctx, A(0, 0, 0), 0xFC, 4), 0u);           /* last legacy dword is reachable */
	fb_stats_reset(fb);
	CHECK_EQ(lo.read(lo.ctx, A(0, 0, 0), 0x100, 4), 0xFFFFFFFFu); /* beyond legacy limit */
	CHECK_EQ(fb->bad_access, 1u);
	CHECK_EQ(o.read(o.ctx, A(0, 0, 0), 0xFFC, 4), 0u);            /* last ECAM dword */
	CHECK_EQ(o.read(o.ctx, A(0, 0, 0), 0x1000, 4), 0xFFFFFFFFu);
	CHECK_EQ(o.read(o.ctx, A(0, 0, 0), 2, 4), 0xFFFFFFFFu);       /* misaligned */
	CHECK_EQ(o.read(o.ctx, A(0, 0, 0), 0, 3), 0xFFFFFFFFu);       /* bad width */
	CHECK_EQ(fb->bad_access, 4u);
	/* device number out of range is a bad access, not a wrap */
	struct ax_pci_addr bad = { 0, 0, 32, 0 };
	CHECK_EQ(o.read(o.ctx, bad, 0, 4), 0xFFFFFFFFu);
	/* subword reads see the right lanes */
	CHECK_EQ(o.read(o.ctx, A(0, 0, 0), 0, 1), 0x11u);
	CHECK_EQ(o.read(o.ctx, A(0, 0, 0), 1, 1), 0x11u);
	CHECK_EQ(o.read(o.ctx, A(0, 0, 0), 2, 1), 0x22u);
	CHECK_EQ(o.read(o.ctx, A(0, 0, 0), 2, 2), 0x2222u);
	/* interrupt pin is read-only, line is rw */
	fb_set_irq(d, 0, 1);
	o.write(o.ctx, A(0, 0, 0), 0x3C, 2, 0x0A0B);
	CHECK_EQ(fb_peek(d, 0x3C, 2), 0x010Bu);
	fb_free(fb);
}


/* Cases added after W13 mutation testing (agent/L01-W13 T022-REVIEW.md survivors 1-6). */
static void survivors(void)
{
	struct fakebus *fb = fb_new();
	struct ax_pci_ops o = fb_ops(fb);
	struct ax_pci_addr a = A(0, 2, 0);
	struct fb_dev *d = fb_add_dev(fb, 0, 0, 2, 0, 1, 2, 0x020000, 0);

	/* (1) size-0 BAR is read-only zero, for mem32 and for both halves of a mem64 */
	fb_set_bar(d, 0, FB_BAR_MEM32, 4096, 0);
	fb_set_bar(d, 0, FB_BAR_MEM32, 0, 0);
	o.write(o.ctx, a, 0x10, 4, 0xFFFFFFFFu);
	CHECK_EQ(o.read(o.ctx, a, 0x10, 4), 0u);
	fb_set_bar(d, 2, FB_BAR_MEM64, 1u << 20, 0);
	fb_set_bar(d, 2, FB_BAR_MEM64, 0, 0);
	o.write(o.ctx, a, 0x18, 4, 0xFFFFFFFFu);
	o.write(o.ctx, a, 0x1C, 4, 0xFFFFFFFFu);
	CHECK_EQ(o.read(o.ctx, a, 0x18, 4), 0u);
	CHECK_EQ(o.read(o.ctx, a, 0x1C, 4), 0u);

	/* (2) preassign masks the address to the BAR alignment and keeps flag bits */
	fb_set_bar(d, 0, FB_BAR_MEM32, 0x10000, 1);
	fb_preassign_bar(d, 0, 0xFEB12345u);
	CHECK_EQ(fb_peek(d, 0x10, 4), 0xFEB10008u);
	fb_set_bar(d, 1, FB_BAR_IO, 32, 0);
	fb_preassign_bar(d, 1, 0xC0A7u);
	CHECK_EQ(fb_peek(d, 0x14, 4), 0xC0A1u);                       /* aligned to 32, bit 0 set */
	fb_set_bar(d, 2, FB_BAR_MEM64, 1u << 20, 0);
	fb_preassign_bar(d, 2, 0x12FFFFFFFFull);                       /* low 20 bits masked off */
	CHECK_EQ(fb_peek(d, 0x18, 4), 0xFFF00004u);
	CHECK_EQ(fb_peek(d, 0x1C, 4), 0x12u);
	fb_set_bar(d, 4, FB_BAR_MEM64, 8ull << 30, 0);                 /* 8 GiB: upper half is size-aligned too */
	fb_preassign_bar(d, 4, 0x1F00000000ull);
	CHECK_EQ(fb_peek(d, 0x20, 4), 0x00000004u);
	CHECK_EQ(fb_peek(d, 0x24, 4), 0x1Eu);                          /* bit 0 of 0x1F masked off */
	CHECK(fb_preassign_bar(d, 6, 0) < 0);

	/* (3) a conventional (non-PCIe) device drops writes to offsets >= 256 */
	fb_set_wmask(d, 0x100, 4, 0xFF);                               /* writable bits exist, but the device is not PCIe */
	o.write(o.ctx, A(0, 2, 0), 0x100, 4, 0xA5A5A5A5u);
	CHECK_EQ(fb_peek(d, 0x100, 4), 0u);
	CHECK_EQ(o.read(o.ctx, A(0, 2, 0), 0x100, 4), 0xFFFFFFFFu);
	fb_set_pcie(d);
	o.write(o.ctx, A(0, 2, 0), 0x100, 4, 0xA5A5A5A5u);             /* now visible, so it lands */
	CHECK_EQ(fb_peek(d, 0x100, 4), 0xA5A5A5A5u);

	/* (4) illegal widths are rejected for writes as well as reads, and change nothing */
	fb_stats_reset(fb);
	fb_poke(d, 0x0C, 4, 0x11223344u);
	fb_set_wmask(d, 0x0C, 4, 0xFF);
	o.write(o.ctx, a, 0x0C, 3, 0xFFFFFFu);
	o.write(o.ctx, a, 0x0C, 0, 0xFFFFFFu);
	o.write(o.ctx, a, 0x0C, 8, 0xFFFFFFu);
	CHECK_EQ(fb_peek(d, 0x0C, 4), 0x11223344u);
	CHECK_EQ(fb->bad_access, 3u);
	CHECK_EQ(o.read(o.ctx, a, 0x0C, 0), 0xFFFFFFFFu);
	CHECK_EQ(o.read(o.ctx, a, 0x0C, 8), 0xFFFFFFFFu);
	CHECK_EQ(fb->bad_access, 5u);

	/* (5) capability builders: exact bytes */
	struct fb_dev *e = fb_add_dev(fb, 0, 0, 3, 0, 1, 2, 0x020000, 0);
	int x = fb_add_msix(e, 17, 2, 0x4000, 3, 0x5008);
	CHECK_EQ(x, 0x40);
	CHECK_EQ(fb_peek(e, 0x40, 1), 0x11u);
	CHECK_EQ(fb_peek(e, 0x42, 2), 16u);                            /* N-1 */
	CHECK_EQ(fb_peek(e, 0x44, 4), 0x4002u);                        /* table offset | BIR */
	CHECK_EQ(fb_peek(e, 0x48, 4), 0x5008u | 3u);                   /* PBA offset | BIR */
	int v = fb_add_virtio_cap(e, 4, 5, 0x1234, 0x56);
	CHECK_EQ(v, 0x4C);
	CHECK_EQ(fb_peek(e, v, 1), 0x09u);
	CHECK_EQ(fb_peek(e, v + 2, 1), 16u);                           /* cap_len */
	CHECK_EQ(fb_peek(e, v + 3, 1), 4u);                            /* cfg_type */
	CHECK_EQ(fb_peek(e, v + 4, 1), 5u);                            /* bar */
	CHECK_EQ(fb_peek(e, v + 8, 4), 0x1234u);
	CHECK_EQ(fb_peek(e, v + 12, 4), 0x56u);
	CHECK_EQ(fb_peek(e, 0x41, 1), (unsigned)v);                    /* chained */
	CHECK_EQ(fb_peek(e, v + 1, 1), 0u);                            /* end of chain */
	int m32 = fb_add_msi(e, 0), m64 = fb_add_msi(e, 1);
	CHECK_EQ(fb_peek(e, m32 + 2, 2), 0u);
	CHECK_EQ(fb_peek(e, m64 + 2, 2), 0x80u);                       /* 64-bit capable */
	CHECK_EQ(m64 - m32, 12);                                       /* 32-bit MSI is 10 bytes, 4-aligned */
	fb_set_subsys(e, 0x1af4, 0x0002);
	CHECK_EQ(o.read(o.ctx, A(0, 3, 0), 0x2C, 4), 0x00021af4u);
	fb_set_irq(e, 9, 3);
	CHECK_EQ(o.read(o.ctx, A(0, 3, 0), 0x3C, 2), 0x0309u);
	o.write(o.ctx, A(0, 3, 0), 0x3C, 2, 0x0F0Fu);                  /* pin stays 3, line becomes 0x0F */
	CHECK_EQ(o.read(o.ctx, A(0, 3, 0), 0x3C, 2), 0x030Fu);
	fb_free(fb);

	/* (6) a bridge whose secondary is 0 does not route, whatever its subordinate says */
	fb = fb_new();
	o = fb_ops(fb);
	fb_add_bridge(fb, 0, 0, 1, 0, 1, 1, 0, 5, 1);                  /* secondary 0, subordinate 5 */
	fb_add_dev(fb, 0, 1, 0, 0, 0xA, 0xB, 0, 0);
	CHECK_EQ(o.read(o.ctx, A(1, 0, 0), 0, 4), 0xFFFFFFFFu);
	CHECK_EQ(fb->unrouted, 1u);
	fb_free(fb);
}

int main(void)
{
	FBT_BEGIN("fakebus self-check (model correctness)");
	status_w1c();
	bar_sizing();
	routing();
	shape();
	survivors();
	return FBT_END();
}
