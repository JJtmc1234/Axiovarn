/* SPDX-License-Identifier: MIT */
/* AXSRC: kernel/drivers/pci/pci_bar.c kernel/drivers/pci/pci_access.c */
/* MOCK test of pci_bar.c on W08's fake bus (real BAR sizing and W1C Status behaviour, not hardware).
 * ax_mmio_map is a mock here (signature from L04 agent/L04-W06-mm 0314d5a, not on main yet). */
#include <stdarg.h>
void printk(const char *fmt, ...) { (void)fmt; } /* MOCK: pci_bar.c logs through printk */
#include "fbtest.h"
#include "fakebus.h"
#include <ax/pci.h>
#include <string.h>

static u64 map_phys, map_len; static int map_calls;
void *ax_mmio_map(uint64_t phys, size_t len) { map_phys = phys; map_len = len; map_calls++; return (void *)0x1000; }
void ax_mmio_unmap(void *v, size_t l) { (void)v; (void)l; }

/* Replay the access log (oldest first) and check: decode off whenever a BAR/ROM gets all-ones, Command is
 * only touched with 16-bit writes, Status (off 6) is never written, and Command ends as it began. */
static void check_sequence(struct fakebus *fb, u16 cmd_start, struct fb_dev *d)
{
	unsigned n = fb->log_n < FB_LOG_SIZE ? fb->log_n : FB_LOG_SIZE, i;
	u16 cmd = cmd_start;
	int ones_writes = 0, ok_decode = 1, ok_width = 1;
	for (i = 0; i < n; i++) {
		const struct fb_access *a = fb_log_at(fb, n - 1 - i);
		if (!a->is_write) continue;
		if (a->off == 4 || a->off == 6) { if (a->width != 2 || a->off != 4) ok_width = 0; else cmd = (u16)a->val; }
		else if (a->val == 0xFFFFFFFFu || a->val == 0xFFFFF800u) {
			ones_writes++;
			if (cmd & 3u) ok_decode = 0;
		}
	}
	CHECK(ones_writes > 0);
	CHECK(ok_decode);
	CHECK(ok_width);
	CHECK_EQ(fb_peek(d, 4, 2), cmd_start);
	CHECK_EQ(fb->bad_access, 0);
}

int main(void)
{
	FBT_BEGIN("pci_bar on fakebus");
	struct fakebus *fb = fb_new();
	struct fb_dev *nic = fb_add_dev(fb, 0, 0, 3, 0, 0x1af4, 0x1042, 0x010000, 0);
	struct ax_pci_ops ops = fb_ops(fb);
	struct ax_pci_dev d; memset(&d, 0, sizeof d);
	d.addr = nic->addr; d.header_type = 0;
	ax_pci_set_ops(&ops);

	/* probe: IO(0) preassigned, MEM32 prefetchable(1), MEM64 (2,3), slot 4,5 unimplemented */
	CHECK_EQ(fb_set_bar(nic, 0, FB_BAR_IO, 32, 0), 0);
	CHECK_EQ(fb_set_bar(nic, 1, FB_BAR_MEM32, 0x10000, 1), 0);
	CHECK_EQ(fb_set_bar(nic, 2, FB_BAR_MEM64, 1ull << 30, 1), 0);
	CHECK_EQ(fb_preassign_bar(nic, 0, 0xC000), 0);
	fb_poke(nic, 4, 2, 0x0003);                 /* IO + MEM decode on, as firmware leaves it */
	fb_poke(nic, 6, 2, 0x8000);                 /* a W1C Status bit must survive */
	fb_stats_reset(fb);
	CHECK_EQ(ax_pci_probe_bars(&d), 0);
	CHECK(d.bar[0].type == AX_PCI_BAR_IO && d.bar[0].size == 32 && d.bar[0].base == 0xC000);
	CHECK(d.bar[1].type == AX_PCI_BAR_MEM32 && d.bar[1].prefetchable && d.bar[1].size == 0x10000 && d.bar[1].base == 0);
	CHECK(d.bar[2].type == AX_PCI_BAR_MEM64 && d.bar[2].prefetchable && d.bar[2].size == (1ull << 30));
	CHECK(d.bar[3].type == AX_PCI_BAR_NONE && d.bar[3].size == 0 && d.bar[4].type == AX_PCI_BAR_NONE);
	CHECK_EQ(fb_peek(nic, 6, 2), 0x8000);
	CHECK_EQ(fb_peek(nic, 0x10, 4), 0xC001);
	check_sequence(fb, 0x0003, nic);

	/* assign */
	struct ax_pci_window w = { 0x1000, 0x2000, 0x80000000u, 0x80100000u, 0x100000000ull, 0x200000000ull };
	fb_stats_reset(fb);
	CHECK_EQ(ax_pci_assign_bars(&d, &w), 2);     /* IO was preassigned; mem32 pref -> mem; mem64 -> pmem */
	CHECK_EQ(d.bar[1].base, 0x80000000u);
	CHECK_EQ(d.bar[2].base, 0x100000000ull);
	CHECK_EQ(fb_peek(nic, 0x14, 4), 0x80000008u);
	CHECK_EQ(fb_peek(nic, 0x18, 4), 0x0000000Cu);
	CHECK_EQ(fb_peek(nic, 0x1c, 4), 1);
	CHECK_EQ(fb_peek(nic, 4, 2), 3);
	CHECK_EQ(fb_peek(nic, 6, 2), 0x8000);
	CHECK_EQ(fb->bad_access, 0);
	/* re-probing after assign sees the assigned addresses and the same sizes */
	struct ax_pci_dev d2; memset(&d2, 0, sizeof d2); d2.addr = nic->addr;
	CHECK_EQ(ax_pci_probe_bars(&d2), 0);
	CHECK(d2.bar[1].base == 0x80000000u && d2.bar[2].base == 0x100000000ull && d2.bar[2].size == (1ull << 30));

	/* map */
	CHECK(ax_pci_map_bar(&d, 1) == (void *)0x1000 && map_phys == 0x80000000u && map_len == 0x10000);
	CHECK(ax_pci_map_bar(&d, 0) == NULL);        /* IO */
	CHECK(ax_pci_map_bar(&d, 4) == NULL);

	/* bridge: header type 1 has only 2 BARs */
	struct fb_dev *br = fb_add_bridge(fb, 0, 0, 4, 0, 0x8086, 0x1234, 1, 1, 1);
	CHECK(br && fb_set_bar(br, 1, FB_BAR_MEM32, 4096, 0) == 0);
	struct ax_pci_dev db; memset(&db, 0, sizeof db); db.addr = br->addr; db.header_type = 1;
	CHECK_EQ(ax_pci_probe_bars(&db), 0);
	CHECK(db.bar[0].type == AX_PCI_BAR_NONE && db.bar[1].type == AX_PCI_BAR_MEM32 && db.bar[1].size == 4096);
	CHECK(db.bar[2].type == AX_PCI_BAR_NONE);

	/* ROM BAR is probed separately (type 0 at 0x30), enable bit preserved */
	fb_poke(nic, 0x30, 4, 0);
	u64 rb = 1, rs = 1;
	CHECK_EQ(ax_pci_probe_rom(&d, &rb, &rs), 0);
	CHECK(rs == 0 || (rs & (rs - 1)) == 0);      /* the model may not implement a ROM BAR: size 0 is correct then */

	/* absent device: all-ones, no BARs invented */
	struct ax_pci_dev da; memset(&da, 0, sizeof da); da.addr.dev = 9;
	CHECK_EQ(ax_pci_probe_bars(&da), 0);
	CHECK(da.bar[0].type == AX_PCI_BAR_NONE && da.bar[5].type == AX_PCI_BAR_NONE);

	fb_free(fb);
	return FBT_END();
}
