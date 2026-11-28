/* SPDX-License-Identifier: MIT */
/* MOCK: pci_cap.c against the fake PCI bus (not hardware). Owner of this file: L01-W06.
 * AXSRC: kernel/drivers/pci/pci_cap.c kernel/drivers/pci/pci_access.c */
#include <ax/pci.h>
#include <ax/pci_ids.h>
#include "fakebus.h"
#include "fbtest.h"
#include <string.h>

static struct ax_pci_dev mkdev(struct fb_dev *d)
{
	struct ax_pci_dev x;
	memset(&x, 0, sizeof x);
	x.addr = d->addr;
	x.vendor = (u16)fb_peek(d, 0, 2);
	x.header_type = (u8)fb_peek(d, 0x0E, 1);
	return x;
}

static void run_view(int legacy)
{
	struct fakebus *fb = fb_new();
	fb_add_host_bridge(fb, 0, 0, 0, 0, 0x8086, 0x29c0);
	struct fb_dev *n = fb_add_dev(fb, 0, 0, 3, 0, 0x1af4, 0x1042, 0x010000, 0);
	int pm = fb_add_cap(n, AX_PCI_CAP_ID_PM, 8);
	int msi = fb_add_msi(n, 1);
	int msix = fb_add_msix(n, 8, 1, 0x2000, 1, 0x3000);
	int v1 = fb_add_virtio_cap(n, AX_PCI_VIRTIO_CFG_COMMON, 4, 0, 0x38);
	int v2 = fb_add_virtio_cap(n, AX_PCI_VIRTIO_CFG_DEVICE, 4, 0x2000, 0x40);
	int pcie = fb_add_cap(n, AX_PCI_CAP_ID_EXP, 0x3C);
	int e1 = fb_add_ext_cap(n, AX_PCI_EXT_CAP_AER, 1, 0x40);
	int e2 = fb_add_ext_cap(n, AX_PCI_EXT_CAP_DSN, 1, 0x0C);
	struct ax_pci_ops ops = legacy ? fb_ops_legacy(fb) : fb_ops(fb);
	ax_pci_set_ops(&ops);
	struct ax_pci_dev d = mkdev(n);
	const char *v = legacy ? "legacy" : "ecam";
	printf("  view %s\n", v);

	CHECK_EQ(ax_pci_find_cap(&d, AX_PCI_CAP_ID_PM), pm);
	CHECK_EQ(ax_pci_find_cap(&d, AX_PCI_CAP_ID_MSI), msi);
	CHECK_EQ(ax_pci_find_cap(&d, AX_PCI_CAP_ID_MSIX), msix);
	CHECK_EQ(ax_pci_find_cap(&d, AX_PCI_CAP_ID_EXP), pcie);
	CHECK_EQ(ax_pci_find_cap(&d, AX_PCI_CAP_ID_SATA), 0);

	struct ax_pci_msi mi;
	CHECK_EQ(ax_pci_msi_info(&d, &mi), 0);
	CHECK_EQ(mi.cap_off, msi);
	CHECK(mi.is64);
	CHECK_EQ(mi.enabled_vectors, 0);

	struct ax_pci_msix mx;
	CHECK_EQ(ax_pci_msix_info(&d, &mx), 0);
	CHECK_EQ(mx.table_size, 8);
	CHECK_EQ(mx.table_bar, 1);
	CHECK_EQ(mx.table_off, 0x2000);
	CHECK_EQ(mx.pba_bar, 1);
	CHECK_EQ(mx.pba_off, 0x3000);

	u16 o = 0, p = 0; int cnt = 0; struct ax_pci_virtio_cap vc; u16 seen[4] = {0};
	while (ax_pci_next_vendor_cap(&d, p, &o) == 1 && cnt < 4) {
		seen[cnt++] = o; p = o;
		CHECK_EQ(ax_pci_virtio_cap(&d, o, &vc), 0);
		CHECK_EQ(vc.bar, 4);
		if (o == v1) { CHECK_EQ(vc.cfg_type, 1); CHECK_EQ(vc.offset, 0); CHECK_EQ(vc.length, 0x38); }
		if (o == v2) { CHECK_EQ(vc.cfg_type, 4); CHECK_EQ(vc.offset, 0x2000); CHECK_EQ(vc.length, 0x40); }
	}
	CHECK_EQ(cnt, 2);
	CHECK(seen[0] == v1 && seen[1] == v2);

	if (legacy) {
		CHECK_EQ(ax_pci_find_ext_cap(&d, AX_PCI_EXT_CAP_AER), 0);   /* unreachable via 0xCF8 */
	} else {
		CHECK_EQ(ax_pci_find_ext_cap(&d, AX_PCI_EXT_CAP_AER), e1);
		CHECK_EQ(ax_pci_find_ext_cap(&d, AX_PCI_EXT_CAP_DSN), e2);
		CHECK_EQ(ax_pci_find_ext_cap(&d, AX_PCI_EXT_CAP_SRIOV), 0);
	}
	/* read-only: no config write may ever have been issued */
	CHECK_EQ(fb->writes, 0);
	/* The legacy view cannot reach 0x100: our one probe there is counted by the model as a bad
	 * access (the real legacy backend returns all-ones for it); the ECAM view must have none. */
	CHECK_EQ(fb->bad_access, legacy ? 1 : 0);
	fb_free(fb);
}

static void malformed(void)
{
	struct fakebus *fb = fb_new();
	struct fb_dev *n = fb_add_dev(fb, 0, 0, 1, 0, 0x1234, 0x0001, 0x020000, 0);
	int a = fb_add_cap(n, 0x09, 16);
	int b = fb_add_cap(n, 0x09, 16);
	struct ax_pci_ops ops = fb_ops(fb);
	ax_pci_set_ops(&ops);
	struct ax_pci_dev d = mkdev(n);
	u16 o = 0, p = 0; int c = 0;

	fb_cap_set_next(n, b, a);                       /* a -> b -> a cycle */
	while (ax_pci_next_vendor_cap(&d, p, &o) == 1 && c < 100) { p = o; c++; }
	CHECK_EQ(c, 2);
	CHECK_EQ(ax_pci_find_cap(&d, 0x55), 0);

	fb_cap_set_next(n, a, a);                       /* self loop */
	CHECK_EQ(ax_pci_find_cap(&d, 0x55), 0);

	fb_poke(n, 0x34, 1, 0x10);                      /* pointer below 0x40 */
	CHECK_EQ(ax_pci_find_cap(&d, 0x09), 0);
	fb_poke(n, 0x34, 1, (u8)(a | 3));               /* low bits must be masked */
	CHECK(ax_pci_find_cap(&d, 0x09) != 0);
	fb_poke(n, 0x34, 1, (u8)a);

	fb_poke(n, 0x06, 2, 0);                         /* status bit 4 clear: no list */
	CHECK_EQ(ax_pci_find_cap(&d, 0x09), 0);
	fb_poke(n, 0x06, 2, 0x10);

	/* PCIe with ext chain loop and garbage */
	int pc = fb_add_cap(n, AX_PCI_CAP_ID_EXP, 0x3C);
	fb_cap_set_next(n, a, b);                       /* repair the legacy chain: a -> b -> pcie */
	fb_cap_set_next(n, b, pc);
	CHECK_EQ(ax_pci_find_cap(&d, AX_PCI_CAP_ID_EXP), pc);
	int e1 = fb_add_ext_cap(n, 0x0001, 1, 0x40);
	int e2 = fb_add_ext_cap(n, 0x0002, 1, 0x40);
	fb_ext_cap_set_next(n, e2, e1);
	CHECK_EQ(ax_pci_find_ext_cap(&d, 0x0003), 0);   /* loop terminates */
	CHECK_EQ(ax_pci_find_ext_cap(&d, 0x0002), e2);
	fb_poke(n, (u16)e1, 4, 0x0001 | (0x102u << 20)); /* unaligned next */
	CHECK_EQ(ax_pci_find_ext_cap(&d, 0x0003), 0);
	fb_poke(n, 0x100, 4, 0);                        /* empty ext space */
	CHECK_EQ(ax_pci_find_ext_cap(&d, 0x0001), 0);
	fb_poke(n, 0x100, 4, 0xFFFFFFFFu);
	CHECK_EQ(ax_pci_find_ext_cap(&d, 0x0001), 0);

	/* vanished device reads all-ones */
	fb_remove(fb, n);
	CHECK_EQ(ax_pci_find_cap(&d, 0x09), 0);
	CHECK_EQ(ax_pci_find_ext_cap(&d, 0x01), 0);
	struct ax_pci_msix mx; CHECK(ax_pci_msix_info(&d, &mx) < 0);
	fb_free(fb);
}

static void bad_fields(void)
{
	struct fakebus *fb = fb_new();
	struct fb_dev *n = fb_add_dev(fb, 0, 0, 1, 0, 0x1234, 0x0002, 0x020000, 0);
	int mx = fb_add_msix(n, 4, 0, 0x1000, 0, 0x2000);
	int vc = fb_add_virtio_cap(n, AX_PCI_VIRTIO_CFG_NOTIFY, 2, 0x1000, 0x100);
	struct ax_pci_ops ops = fb_ops(fb);
	ax_pci_set_ops(&ops);
	struct ax_pci_dev d = mkdev(n);
	struct ax_pci_msix m; struct ax_pci_virtio_cap v;

	fb_poke(n, (u16)(mx + 4), 4, 6);                /* reserved BIR */
	CHECK(ax_pci_msix_info(&d, &m) < 0);
	fb_poke(n, (u16)(mx + 4), 4, 0x1000);
	fb_poke(n, (u16)(mx + 2), 2, 0x7FF);            /* table size 2048 */
	CHECK_EQ(ax_pci_msix_info(&d, &m), 0);
	CHECK_EQ(m.table_size, 2048);

	CHECK(ax_pci_virtio_cap(&d, (u16)vc, &v) < 0);  /* fb makes len 16: notify needs 20 */
	fb_poke(n, (u16)(vc + 2), 1, 20);
	CHECK_EQ(ax_pci_virtio_cap(&d, (u16)vc, &v), 0);
	fb_poke(n, (u16)(vc + 4), 1, 6);                /* bar > 5 */
	CHECK(ax_pci_virtio_cap(&d, (u16)vc, &v) < 0);
	fb_poke(n, (u16)(vc + 4), 1, 2);
	fb_poke(n, (u16)(vc + 2), 1, 8);                /* len < 16 */
	CHECK(ax_pci_virtio_cap(&d, (u16)vc, &v) < 0);
	CHECK(ax_pci_virtio_cap(&d, 0x10, &v) < 0);     /* offset below 0x40 */
	CHECK(ax_pci_virtio_cap(&d, 0xF1, &v) < 0);     /* unaligned */
	fb_free(fb);
}

static void null_args(void)
{
	struct fakebus *fb = fb_new();
	struct fb_dev *n = fb_add_dev(fb, 0, 0, 1, 0, 0x1234, 0x0003, 0x020000, 0);
	int mx = fb_add_msix(n, 4, 0, 0x1000, 0, 0x2000);
	fb_add_msi(n, 0);
	int vc = fb_add_virtio_cap(n, AX_PCI_VIRTIO_CFG_COMMON, 0, 0, 0x10);
	struct ax_pci_ops ops = fb_ops(fb);
	ax_pci_set_ops(&ops);
	struct ax_pci_dev d = mkdev(n);
	u16 o = 0;
	struct ax_pci_msix m; struct ax_pci_msi mi; struct ax_pci_virtio_cap v;
	(void)mx;
	CHECK_EQ(ax_pci_find_cap(NULL, AX_PCI_CAP_ID_MSI), 0);
	CHECK_EQ(ax_pci_find_ext_cap(NULL, 1), 0);
	CHECK(ax_pci_msi_info(NULL, &mi) < 0);
	CHECK(ax_pci_msi_info(&d, NULL) < 0);
	CHECK(ax_pci_msix_info(NULL, &m) < 0);
	CHECK(ax_pci_msix_info(&d, NULL) < 0);
	CHECK_EQ(ax_pci_next_vendor_cap(NULL, 0, &o), 0);
	CHECK_EQ(ax_pci_next_vendor_cap(&d, 0, NULL), 0);
	CHECK(ax_pci_virtio_cap(NULL, (u16)vc, &v) < 0);
	CHECK(ax_pci_virtio_cap(&d, (u16)vc, NULL) < 0);
	/* out structs untouched on failure */
	memset(&m, 0xA5, sizeof m);
	fb_poke(n, (u16)(mx + 4), 4, 7);               /* reserved BIR */
	CHECK(ax_pci_msix_info(&d, &m) < 0);
	CHECK_EQ(((unsigned char *)&m)[0], 0xA5);
	CHECK_EQ(((unsigned char *)&m)[sizeof m - 1], 0xA5);
	fb_free(fb);
}

/* ---- gap-closing tests (from W13's mutation review): raw config bytes via the fb_poke backdoor ---- */
static struct fb_dev *rawdev(struct fakebus *fb, u8 slot)
{
	struct fb_dev *n = fb_add_dev(fb, 0, 0, slot, 0, 0x1234, 0x0100 + slot, 0x020000, 0);
	fb_poke(n, 0x06, 2, 0x10);   /* status: capability list present */
	fb_poke(n, 0x34, 1, 0x40);   /* list head */
	return n;
}
static void rawcap(struct fb_dev *n, u8 off, u8 id, u8 next)
{
	fb_poke(n, off, 1, id);
	fb_poke(n, (u16)(off + 1), 1, next);
}
static void virtio_raw(struct fb_dev *n, u8 off, u8 len, u8 type, u8 bar, u32 offs, u32 length, u32 mult)
{
	rawcap(n, off, AX_PCI_CAP_ID_VNDR, 0);
	fb_poke(n, (u16)(off + 2), 1, len);
	fb_poke(n, (u16)(off + 3), 1, type);
	fb_poke(n, (u16)(off + 4), 1, bar);
	fb_poke(n, (u16)(off + 8), 4, offs);
	fb_poke(n, (u16)(off + 12), 4, length);
	fb_poke(n, (u16)(off + 16), 4, mult);
}

static void virtio_gaps(void)
{
	struct fakebus *fb = fb_new();
	struct fb_dev *n = rawdev(fb, 1);
	struct ax_pci_ops ops = fb_ops(fb);
	ax_pci_set_ops(&ops);
	struct ax_pci_dev d = mkdev(n);
	struct ax_pci_virtio_cap v;

	virtio_raw(n, 0x40, 20, 2, 3, 0x1000, 0x200, 0x12345678);        /* notify, multiplier read from +16 */
	CHECK_EQ(ax_pci_virtio_cap(&d, 0x40, &v), 0);
	CHECK_EQ(v.notify_mult, 0x12345678);
	CHECK_EQ(v.cfg_type, 2); CHECK_EQ(v.bar, 3); CHECK_EQ(v.offset, 0x1000); CHECK_EQ(v.length, 0x200);
	CHECK_EQ(v.cap_off, 0x40);
	virtio_raw(n, 0x40, 24, 1, 0, 0, 0x38, 0x55);                    /* non-notify: multiplier stays 0 */
	CHECK_EQ(ax_pci_virtio_cap(&d, 0x40, &v), 0);
	CHECK_EQ(v.notify_mult, 0);
	virtio_raw(n, 0xEC, 20, 2, 0, 0, 4, 7);                          /* notify ends exactly at 0x100: ok */
	CHECK_EQ(ax_pci_virtio_cap(&d, 0xEC, &v), 0);
	CHECK_EQ(v.notify_mult, 7);
	virtio_raw(n, 0xF0, 20, 2, 0, 0, 4, 7);                          /* notify would run past 0x100 */
	CHECK(ax_pci_virtio_cap(&d, 0xF0, &v) < 0);

	/* non-notify caps with a valid id isolate the min/max offset, alignment, id and length checks */
	virtio_raw(n, 0x40, 16, 1, 0, 0, 4, 0);                          /* lowest valid offset, min len */
	CHECK_EQ(ax_pci_virtio_cap(&d, 0x40, &v), 0);
	virtio_raw(n, 0xF0, 16, 1, 0, 0, 4, 0);                          /* last cap ending exactly at 0x100 */
	CHECK_EQ(ax_pci_virtio_cap(&d, 0xF0, &v), 0);
	virtio_raw(n, 0xF0, 17, 1, 0, 0, 4, 0);                          /* length runs past 0x100 */
	CHECK(ax_pci_virtio_cap(&d, 0xF0, &v) < 0);
	virtio_raw(n, 0xF4, 16, 1, 0, 0, 4, 0);                          /* offset above 0xF0 */
	CHECK(ax_pci_virtio_cap(&d, 0xF4, &v) < 0);
	virtio_raw(n, 0x3C, 16, 1, 0, 0, 4, 0);                          /* offset below 0x40 */
	CHECK(ax_pci_virtio_cap(&d, 0x3C, &v) < 0);
	virtio_raw(n, 0x44, 16, 1, 0, 0, 4, 0);
	fb_poke(n, 0x41, 1, AX_PCI_CAP_ID_VNDR);                         /* misaligned offset, valid id there */
	fb_poke(n, 0x43, 1, 16);
	CHECK(ax_pci_virtio_cap(&d, 0x41, &v) < 0);
	CHECK_EQ(ax_pci_virtio_cap(&d, 0x44, &v), 0);
	virtio_raw(n, 0x50, 16, 1, 0, 0, 4, 0);
	fb_poke(n, 0x50, 1, AX_PCI_CAP_ID_MSI);                          /* wrong capability id */
	CHECK(ax_pci_virtio_cap(&d, 0x50, &v) < 0);
	virtio_raw(n, 0x60, 15, 1, 0, 0, 4, 0);                          /* len one below minimum */
	CHECK(ax_pci_virtio_cap(&d, 0x60, &v) < 0);
	virtio_raw(n, 0x60, 16, 1, 5, 0, 4, 0);                          /* bar 5 ok, 6 rejected */
	CHECK_EQ(ax_pci_virtio_cap(&d, 0x60, &v), 0);
	CHECK_EQ(v.bar, 5);
	virtio_raw(n, 0x60, 16, 1, 6, 0, 4, 0);
	CHECK(ax_pci_virtio_cap(&d, 0x60, &v) < 0);
	fb_free(fb);
}

static void header_and_ptr_gaps(void)
{
	struct fakebus *fb = fb_new();
	struct fb_dev *n = rawdev(fb, 1);
	struct ax_pci_ops ops = fb_ops(fb);
	ax_pci_set_ops(&ops);
	struct ax_pci_dev d = mkdev(n);

	/* standard pointer 0x34 holds the real chain; CardBus pointer 0x14 holds a decoy (id 0x33) */
	rawcap(n, 0x40, 0x44, 0); rawcap(n, 0x60, 0x33, 0);
	fb_poke(n, 0x34, 1, 0x40); fb_poke(n, 0x14, 1, 0x60);
	d.header_type = 0x00; CHECK_EQ(ax_pci_find_cap(&d, 0x44), 0x40); CHECK_EQ(ax_pci_find_cap(&d, 0x33), 0);
	d.header_type = 0x01; CHECK_EQ(ax_pci_find_cap(&d, 0x44), 0x40);
	d.header_type = 0x80; CHECK_EQ(ax_pci_find_cap(&d, 0x44), 0x40);   /* multifunction bit is not CardBus */
	d.header_type = 0x02; CHECK_EQ(ax_pci_find_cap(&d, 0x33), 0x60); CHECK_EQ(ax_pci_find_cap(&d, 0x44), 0);
	d.header_type = 0x82; CHECK_EQ(ax_pci_find_cap(&d, 0x33), 0x60);   /* CardBus + multifunction bit */
	d.header_type = 0x00;

	/* pointer 0x3C is below the first legal capability offset; 0x40 is the first legal one */
	fb_poke(n, 0x3C, 1, 0x09); fb_poke(n, 0x3D, 1, 0);
	fb_poke(n, 0x34, 1, 0x3C);
	CHECK_EQ(ax_pci_find_cap(&d, 0x09), 0);
	fb_poke(n, 0x34, 1, 0x40);
	CHECK_EQ(ax_pci_find_cap(&d, 0x44), 0x40);
	/* next pointer below 0x40 inside the chain ends it */
	rawcap(n, 0x40, 0x44, 0x3C);
	CHECK_EQ(ax_pci_find_cap(&d, 0x09), 0);
	fb_free(fb);
}

static void ext_gaps(void)
{
	struct fakebus *fb = fb_new();
	struct fb_dev *p = rawdev(fb, 1);
	struct fb_dev *q = rawdev(fb, 2);
	struct ax_pci_ops ops = fb_ops(fb);
	ax_pci_set_ops(&ops);
	struct ax_pci_dev dp = mkdev(p), dq = mkdev(q);

	/* p: PCIe cap present; ext chain 0x100 (id 1) -> 0x140 (id 2) -> end */
	rawcap(p, 0x40, AX_PCI_CAP_ID_EXP, 0);
	fb_set_pcie(p);
	fb_poke(p, 0x100, 4, 0x0001u | (1u << 16) | (0x140u << 20));
	fb_poke(p, 0x140, 4, 0x0002u | (1u << 16));
	CHECK_EQ(ax_pci_find_ext_cap(&dp, 1), 0x100);                   /* first header is checked too */
	CHECK_EQ(ax_pci_find_ext_cap(&dp, 2), 0x140);
	CHECK_EQ(ax_pci_find_ext_cap(&dp, 3), 0);
	/* next pointer below 0x100 ends the chain (an id placed at 0xFC must not be returned) */
	fb_poke(p, 0xFC, 4, 0x0042);
	fb_poke(p, 0x100, 4, 0x0001u | (0x0FCu << 20));
	CHECK_EQ(ax_pci_find_ext_cap(&dp, 0x42), 0);
	/* top of space: 0xFFC is reachable, a next of 0 ends */
	fb_poke(p, 0x100, 4, 0x0001u | (0xFFCu << 20));
	fb_poke(p, 0xFFC, 4, 0x0077);
	CHECK_EQ(ax_pci_find_ext_cap(&dp, 0x77), 0xFFC);

	/* q: extended space visible and populated, but no PCIe capability: not a PCIe function */
	fb_set_pcie(q);
	fb_poke(q, 0x100, 4, 0x0001u | (1u << 16));
	CHECK_EQ(ax_pci_find_ext_cap(&dq, 1), 0);
	rawcap(q, 0x40, AX_PCI_CAP_ID_EXP, 0);
	CHECK_EQ(ax_pci_find_ext_cap(&dq, 1), 0x100);
	fb_free(fb);
}

static void msi_gaps(void)
{
	struct fakebus *fb = fb_new();
	struct fb_dev *n = rawdev(fb, 1);
	struct ax_pci_ops ops = fb_ops(fb);
	ax_pci_set_ops(&ops);
	struct ax_pci_dev d = mkdev(n);
	struct ax_pci_msi m;
	rawcap(n, 0x40, AX_PCI_CAP_ID_MSI, 0);
	/* ctrl: bit0 enable, bits3:1 MMC (log2 max), bits6:4 MME (log2 enabled), bit7 64-bit, bit8 per-vector mask */
	fb_poke(n, 0x42, 2, 0x0001u | (5u << 1) | (3u << 4) | 0x100u);
	CHECK_EQ(ax_pci_msi_info(&d, &m), 0);
	CHECK_EQ(m.cap_off, 0x40); CHECK_EQ(m.max_vectors, 32); CHECK_EQ(m.enabled_vectors, 8);
	CHECK(!m.is64); CHECK(m.maskable);
	fb_poke(n, 0x42, 2, 0x0001u | (0u << 1) | (0u << 4) | 0x80u);
	CHECK_EQ(ax_pci_msi_info(&d, &m), 0);
	CHECK_EQ(m.max_vectors, 1); CHECK_EQ(m.enabled_vectors, 1); CHECK(m.is64); CHECK(!m.maskable);
	fb_poke(n, 0x42, 2, 0x0001u | (2u << 1) | (1u << 4));
	CHECK_EQ(ax_pci_msi_info(&d, &m), 0);
	CHECK_EQ(m.max_vectors, 4); CHECK_EQ(m.enabled_vectors, 2);
	fb_poke(n, 0x42, 2, (4u << 1) | (2u << 4));                    /* enable bit clear: 0 enabled */
	CHECK_EQ(ax_pci_msi_info(&d, &m), 0);
	CHECK_EQ(m.max_vectors, 16); CHECK_EQ(m.enabled_vectors, 0);
	fb_poke(n, 0x42, 2, 0x0001u | (7u << 1) | (6u << 4));          /* reserved encodings clamp to 32 */
	CHECK_EQ(ax_pci_msi_info(&d, &m), 0);
	CHECK_EQ(m.max_vectors, 32); CHECK_EQ(m.enabled_vectors, 32);
	fb_poke(n, 0x42, 2, 0x0001u | (6u << 1) | (7u << 4));
	CHECK_EQ(ax_pci_msi_info(&d, &m), 0);
	CHECK_EQ(m.max_vectors, 32); CHECK_EQ(m.enabled_vectors, 32);
	fb_free(fb);
}

static void msix_gaps(void)
{
	struct fakebus *fb = fb_new();
	struct fb_dev *n = rawdev(fb, 1);
	struct ax_pci_ops ops = fb_ops(fb);
	ax_pci_set_ops(&ops);
	struct ax_pci_dev d = mkdev(n);
	struct ax_pci_msix m;
	rawcap(n, 0x40, AX_PCI_CAP_ID_MSIX, 0);
	fb_poke(n, 0x42, 2, 0x8000u | 0x000Fu);                         /* enable bit must not leak into size */
	fb_poke(n, 0x44, 4, 0x4000u | 1u);                              /* table: BAR1, off 0x4000 */
	fb_poke(n, 0x48, 4, 0x9000u | 5u);                              /* PBA:   BAR5, off 0x9000 (differs) */
	CHECK_EQ(ax_pci_msix_info(&d, &m), 0);
	CHECK_EQ(m.table_size, 16);
	CHECK_EQ(m.table_bar, 1); CHECK_EQ(m.table_off, 0x4000);
	CHECK_EQ(m.pba_bar, 5);   CHECK_EQ(m.pba_off, 0x9000);
	CHECK_EQ(m.cap_off, 0x40);
	fb_poke(n, 0x48, 4, 0x9000u | 6u);                              /* reserved PBA BIR rejected */
	CHECK(ax_pci_msix_info(&d, &m) < 0);
	fb_poke(n, 0x48, 4, 0x9000u | 7u);
	CHECK(ax_pci_msix_info(&d, &m) < 0);
	fb_poke(n, 0x48, 4, 0x9000u | 0u);                              /* BAR0 is valid */
	CHECK_EQ(ax_pci_msix_info(&d, &m), 0); CHECK_EQ(m.pba_bar, 0);
	fb_poke(n, 0x44, 4, 0x4000u | 7u);                              /* reserved table BIR rejected */
	CHECK(ax_pci_msix_info(&d, &m) < 0);
	fb_poke(n, 0x44, 4, 0x4000u | 5u);
	CHECK_EQ(ax_pci_msix_info(&d, &m), 0); CHECK_EQ(m.table_bar, 5);
	/* cap at 0xF4 (last offset whose 12 bytes fit) works; at 0xF8 it would run past 0xFF */
	rawcap(n, 0x40, 0x01, 0xF4);
	rawcap(n, 0xF4, AX_PCI_CAP_ID_MSIX, 0);
	fb_poke(n, 0xF6, 2, 3); fb_poke(n, 0xF8, 4, 0x2000u | 2u); fb_poke(n, 0xFC, 4, 0x3000u | 2u);
	CHECK_EQ(ax_pci_msix_info(&d, &m), 0);
	CHECK_EQ(m.cap_off, 0xF4); CHECK_EQ(m.table_size, 4); CHECK_EQ(m.table_off, 0x2000);
	rawcap(n, 0x40, 0x01, 0xF8);
	rawcap(n, 0xF8, AX_PCI_CAP_ID_MSIX, 0);
	fb_set_pcie(n);                                  /* make 0x100 readable (valid BIR 0) so only the offset rule rejects */
	fb_poke(n, 0xFC, 4, 0x2000u | 2u); fb_poke(n, 0x100, 4, 0x3000u);
	CHECK(ax_pci_msix_info(&d, &m) < 0);
	fb_free(fb);
}

/* A virtio cap that ax_pci_virtio_cap rejects (-1) is NOT the end of the list: the caller skips it
 * and keeps advancing ax_pci_next_vendor_cap with prev = the rejected offset (virtio spec: ignore
 * caps with bar > 5). */
static void skip_bad_virtio(void)
{
	struct fakebus *fb = fb_new();
	struct fb_dev *n = rawdev(fb, 1);
	struct ax_pci_ops ops = fb_ops(fb);
	ax_pci_set_ops(&ops);
	struct ax_pci_dev d = mkdev(n);
	virtio_raw(n, 0x40, 16, 1, 7, 0, 4, 0);          /* bar 7: must be skipped */
	virtio_raw(n, 0x60, 16, 4, 2, 0x10, 0x20, 0);    /* good */
	fb_poke(n, 0x41, 1, 0x60);
	u16 o = 0, p = 0; int good = 0, bad = 0, n_iter = 0; struct ax_pci_virtio_cap v;
	while (ax_pci_next_vendor_cap(&d, p, &o) == 1 && n_iter++ < 8) {
		p = o;                                       /* advance even when the cap is rejected */
		if (ax_pci_virtio_cap(&d, o, &v) < 0) { bad++; continue; }
		good++;
		CHECK_EQ(v.cfg_type, 4); CHECK_EQ(v.bar, 2);
	}
	CHECK_EQ(bad, 1); CHECK_EQ(good, 1);
	fb_free(fb);
}

static void chain_gaps(void)
{
	struct fakebus *fb = fb_new();
	struct fb_dev *n = rawdev(fb, 1);
	struct ax_pci_ops ops = fb_ops(fb);
	ax_pci_set_ops(&ops);
	struct ax_pci_dev d = mkdev(n);
	u16 o = 0x1234;
	rawcap(n, 0x40, AX_PCI_CAP_ID_PM, 0x50);
	rawcap(n, 0x50, AX_PCI_CAP_ID_VNDR, 0x60);
	rawcap(n, 0x60, AX_PCI_CAP_ID_VNDR, 0);
	fb_poke(n, 0x34, 1, 0x40);
	CHECK_EQ(ax_pci_next_vendor_cap(&d, 0, &o), 1);     CHECK_EQ(o, 0x50);
	CHECK_EQ(ax_pci_next_vendor_cap(&d, 0x40, &o), 1);  CHECK_EQ(o, 0x50);   /* prev is a non-vendor cap */
	CHECK_EQ(ax_pci_next_vendor_cap(&d, 0x50, &o), 1);  CHECK_EQ(o, 0x60);
	o = 0x1234;
	CHECK_EQ(ax_pci_next_vendor_cap(&d, 0x60, &o), 0);  CHECK_EQ(o, 0x1234);  /* end: *off untouched */
	CHECK_EQ(ax_pci_next_vendor_cap(&d, 0x70, &o), 0);  CHECK_EQ(o, 0x1234);  /* prev not on chain: no restart */
	CHECK_EQ(ax_pci_next_vendor_cap(&d, 0x51, &o), 0);                        /* off-by-one is not on chain */
	fb_free(fb);
}

int main(void)
{
	FBT_BEGIN("pci_cap");
	run_view(0);
	run_view(1);
	malformed();
	bad_fields();
	null_args();
	virtio_gaps();
	header_and_ptr_gaps();
	ext_gaps();
	msi_gaps();
	msix_gaps();
	chain_gaps();
	skip_bad_virtio();
	return FBT_END();
}
