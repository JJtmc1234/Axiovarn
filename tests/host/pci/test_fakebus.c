/* SPDX-License-Identifier: MIT */
/* MOCK self-test of the fake PCI bus model itself (does the model behave like real config space?). */
#include "fbtest.h"
#include "fakebus.h"
#include "fakebus_ports.h"

static struct ax_pci_addr A(u8 b, u8 d, u8 f) { struct ax_pci_addr a = { 0, b, d, f }; return a; }

int main(void)
{
	FBT_BEGIN("fakebus model");
	struct fakebus *fb = fb_new();
	struct ax_pci_ops o = fb_ops(fb), lo = fb_ops_legacy(fb);

	/* absent device: all-ones at every width */
	CHECK_EQ(o.read(o.ctx, A(0, 5, 0), 0, 4), 0xFFFFFFFFu);
	CHECK_EQ(o.read(o.ctx, A(0, 5, 0), 0, 2), 0xFFFFu);
	CHECK_EQ(o.read(o.ctx, A(0, 5, 0), 0, 1), 0xFFu);

	struct fb_dev *d = fb_add_dev(fb, 0, 0, 3, 0, 0x1af4, 0x1042, 0x010000, 1);
	CHECK(d && !fb_add_dev(fb, 0, 0, 3, 0, 1, 1, 0, 0));       /* duplicate rejected */
	CHECK_EQ(o.read(o.ctx, A(0, 3, 0), 0, 4), 0x10421af4u);
	CHECK_EQ(o.read(o.ctx, A(0, 3, 0), 8, 4), 0x01000001u);
	CHECK_EQ(o.read(o.ctx, A(0, 3, 0), 2, 2), 0x1042u);         /* true width */

	/* BAR sizing: mem32 prefetchable 64 KiB, mem64 16 MiB, io 32 */
	CHECK_EQ(fb_set_bar(d, 0, FB_BAR_MEM32, 0x10000, 1), 0);
	CHECK_EQ(fb_set_bar(d, 2, FB_BAR_MEM64, 16u << 20, 0), 0);
	CHECK_EQ(fb_set_bar(d, 4, FB_BAR_IO, 32, 0), 0);
	CHECK(fb_set_bar(d, 5, FB_BAR_MEM64, 4096, 0) < 0);         /* no room for upper half */
	CHECK(fb_set_bar(d, 1, FB_BAR_MEM32, 100, 0) < 0);          /* not a power of two */
	o.write(o.ctx, A(0, 3, 0), 0x10, 4, 0xFFFFFFFF);
	CHECK_EQ(o.read(o.ctx, A(0, 3, 0), 0x10, 4), 0xFFFF0008u);  /* size mask | prefetch flag */
	o.write(o.ctx, A(0, 3, 0), 0x18, 4, 0xFFFFFFFF);
	o.write(o.ctx, A(0, 3, 0), 0x1C, 4, 0xFFFFFFFF);
	CHECK_EQ(o.read(o.ctx, A(0, 3, 0), 0x18, 4), 0xFF000004u);  /* 64-bit type bits */
	CHECK_EQ(o.read(o.ctx, A(0, 3, 0), 0x1C, 4), 0xFFFFFFFFu);  /* upper half all writable */
	o.write(o.ctx, A(0, 3, 0), 0x20, 4, 0xFFFFFFFF);
	CHECK_EQ(o.read(o.ctx, A(0, 3, 0), 0x20, 4), 0xFFFFFFE1u);
	/* restore and assign */
	o.write(o.ctx, A(0, 3, 0), 0x10, 4, 0xFEB10000u);
	CHECK_EQ(o.read(o.ctx, A(0, 3, 0), 0x10, 4), 0xFEB10008u);
	o.write(o.ctx, A(0, 3, 0), 0x10, 4, 0xFEB12345u);           /* low bits below size are read-only */
	CHECK_EQ(o.read(o.ctx, A(0, 3, 0), 0x10, 4), 0xFEB10008u);
	/* byte-wide write reaches only its byte */
	o.write(o.ctx, A(0, 3, 0), 0x12, 1, 0xAB);
	CHECK_EQ(o.read(o.ctx, A(0, 3, 0), 0x10, 4), 0xFEAB0008u);
	CHECK_EQ(fb_preassign_bar(d, 2, 0x1234500000ull), 0);
	CHECK_EQ(fb_peek(d, 0x18, 4), 0x34000004u);
	CHECK_EQ(fb_peek(d, 0x1C, 4), 0x12u);

	/* Status: W1C bits clear on write-1, other bits untouched; command is plain rw with ro bits */
	fb_poke(d, 0x06, 2, 0x8110);                                /* parity error + cap list ro bit */
	o.write(o.ctx, A(0, 3, 0), 0x06, 2, 0x8000);
	CHECK_EQ(o.read(o.ctx, A(0, 3, 0), 0x06, 2), 0x0110u);
	o.write(o.ctx, A(0, 3, 0), 0x06, 2, 0x0000);                /* writing zero changes nothing */
	CHECK_EQ(o.read(o.ctx, A(0, 3, 0), 0x06, 2), 0x0110u);
	o.write(o.ctx, A(0, 3, 0), 0x04, 2, 0xFFFF);
	CHECK_EQ(o.read(o.ctx, A(0, 3, 0), 0x04, 2), 0x0547u);

	/* 32-bit write over Command+Status clears W1C status bits: the reason backends must not RMW */
	fb_poke(d, 0x06, 2, 0x4000);
	o.write(o.ctx, A(0, 3, 0), 0x04, 4, 0x40000003u);          /* Command write; upper half hits Status W1C */
	CHECK_EQ(fb_peek(d, 0x06, 2), 0x0000u);

	/* capability chain */
	struct fb_dev *e = fb_add_dev(fb, 0, 0, 4, 0, 0x1af4, 0x1041, 0x020000, 0);
	int c1 = fb_add_cap(e, 0x09, 16), c2 = fb_add_msix(e, 8, 1, 0x2000, 1, 0x3000), c3 = fb_add_msi(e, 1);
	CHECK(c1 == 0x40 && c2 == 0x50 && c3 == 0x5C);
	CHECK_EQ(o.read(o.ctx, A(0, 4, 0), 0x34, 1), 0x40u);
	CHECK_EQ(fb_peek(e, 0x41, 1), 0x50u);
	CHECK_EQ(fb_peek(e, 0x51, 1), 0x5Cu);
	CHECK_EQ(fb_peek(e, 0x06, 2) & 0x10, 0x10u);                /* status bit 4 */
	CHECK_EQ(fb_add_virtio_cap(e, 2, 1, 0x1000, 0x100) >= 0, 1);
	CHECK_EQ(fb_peek(e, 0x50 + 2, 2) & 0x7FF, 7u);              /* table size N-1 */
	o.write(o.ctx, A(0, 4, 0), 0x50 + 2, 2, 0xFFFF);
	CHECK_EQ(fb_peek(e, 0x50 + 2, 2), 0xC007u);                 /* only enable+mask bits writable */
	fb_cap_set_next(e, c1, c1);                                 /* self-loop for guard tests */
	CHECK_EQ(fb_peek(e, 0x41, 1), 0x40u);

	/* ECAM vs legacy views */
	int x1 = fb_add_ext_cap(e, 0x0001, 1, 0x40), x2 = fb_add_ext_cap(e, 0x000E, 1, 0x10);
	CHECK(x1 == 0x100 && x2 == 0x140);
	CHECK_EQ(o.read(o.ctx, A(0, 4, 0), 0x100, 4), 0x14000000u + 0x10001u);
	CHECK_EQ(lo.read(lo.ctx, A(0, 4, 0), 0x100, 4), 0xFFFFFFFFu);  /* legacy cannot reach it */
	CHECK_EQ(o.read(o.ctx, A(0, 3, 0), 0x100, 4), 0xFFFFFFFFu);    /* conventional PCI device */
	CHECK_EQ(lo.read(lo.ctx, A(0, 4, 0), 0, 2), 0x1af4u);
	fb_stats_reset(fb);
	CHECK_EQ(o.read(o.ctx, A(0, 4, 0), 1, 2), 0xFFFFu);            /* misaligned is a contract violation */
	CHECK_EQ(fb->bad_access, 1u);

	/* bridge routing: bus 1 unreachable until the bridge is programmed */
	struct fb_dev *br = fb_add_bridge(fb, 0, 0, 5, 0, 0x8086, 0x3420, 0, 0, 0);
	struct fb_dev *dd = fb_add_dev(fb, 0, 1, 0, 0, 0x10ec, 0x8168, 0x020000, 0);
	CHECK(br && dd);
	CHECK_EQ(o.read(o.ctx, A(1, 0, 0), 0, 4), 0xFFFFFFFFu);
	CHECK_EQ(fb->unrouted, 1u);
	o.write(o.ctx, A(0, 5, 0), 0x18, 1, 0);
	o.write(o.ctx, A(0, 5, 0), 0x19, 1, 1);
	o.write(o.ctx, A(0, 5, 0), 0x1A, 1, 1);
	CHECK_EQ(o.read(o.ctx, A(1, 0, 0), 0, 4), 0x816810ecu);
	CHECK_EQ(o.read(o.ctx, A(0, 5, 0), 0x0E, 1), 0x01u);           /* type 1 header */
	CHECK_EQ(o.read(o.ctx, A(0, 5, 0), 0x08, 4) >> 8, 0x060400u);
	/* nested bridge with preconfigured numbering */
	fb_add_bridge(fb, 0, 1, 1, 0, 0x8086, 0x3421, 2, 3, 1);
	fb_add_dev(fb, 0, 3, 0, 0, 0xdead, 0xbeef, 0x0c0330, 0);
	/* bridge 0:5.0 has sub=1, so it does not forward bus 3 yet */
	CHECK_EQ(o.read(o.ctx, A(3, 0, 0), 0, 4), 0xFFFFFFFFu);
	o.write(o.ctx, A(0, 5, 0), 0x1A, 1, 3);                         /* widen subordinate */
	CHECK_EQ(o.read(o.ctx, A(3, 0, 0), 0, 4), 0xbeefdeadu);
	CHECK_EQ(o.read(o.ctx, A(2, 0, 0), 0, 4), 0xFFFFFFFFu);         /* routed, nothing there */

	/* multifunction + remove */
	struct fb_dev *m = fb_add_dev(fb, 0, 0, 6, 0, 1, 2, 0x030000, 0);
	fb_set_multifunction(m);
	CHECK_EQ(o.read(o.ctx, A(0, 6, 0), 0x0E, 1), 0x80u);
	fb_remove(fb, m);
	CHECK_EQ(o.read(o.ctx, A(0, 6, 0), 0, 4), 0xFFFFFFFFu);

	/* write log: widths are preserved */
	fb_stats_reset(fb);
	o.write(o.ctx, A(0, 3, 0), 0x04, 2, 3);
	CHECK_EQ(fb->writes_w[2], 1u);
	CHECK_EQ(fb_log_at(fb, 0)->width, 2u);

	/* port-I/O layer: 0xCF8/0xCFC at true widths */
	fb_ports_attach(fb);
	mock_outl(0xCF8, 0x80000000u | (3u << 11) | 0x00);
	CHECK_EQ(mock_inl(0xCFC), 0x10421af4u);
	CHECK_EQ(mock_inw(0xCFE), 0x1042u);
	mock_outl(0xCF8, 0x80000000u | (3u << 11) | 0x04);
	mock_outw(0xCFC, 0x0003);
	CHECK_EQ(fb_peek(d, 4, 2), 0x0003u);
	mock_outl(0xCF8, (3u << 11));                                /* enable bit clear */
	CHECK_EQ(mock_inl(0xCFC), 0xFFFFFFFFu);

	fb_free(fb);
	return FBT_END();
}
