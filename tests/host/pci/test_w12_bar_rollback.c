// SPDX-License-Identifier: MIT
/* AXSRC: kernel/drivers/pci/pci_bar.c kernel/drivers/pci/pci_access.c */
/* L01-W12 review, MOCK (fake bus): a failed BAR verify rolls back the window cursor but leaves the
 * programmed address in the BAR register, so the next allocation can overlap it. */
#include <stdarg.h>
void printk(const char *fmt, ...) { (void)fmt; } /* MOCK: pci_bar.c logs through printk */
#include "fbtest.h"
#include "fakebus.h"
#include <ax/pci.h>
#include <string.h>
void *ax_mmio_map(uint64_t p, size_t l) { (void)p; (void)l; return 0; }
void ax_mmio_unmap(void *v, size_t l) { (void)v; (void)l; }
int main(void)
{
	FBT_BEGIN("w12 bar assign rollback");
	struct fakebus *fb = fb_new();
	struct fb_dev *dv = fb_add_dev(fb, 0, 0, 3, 0, 0x1af4, 0x1042, 0x010000, 0);
	struct ax_pci_ops ops = fb_ops(fb);
	struct ax_pci_dev d; memset(&d, 0, sizeof d);
	d.addr = dv->addr;
	CHECK_EQ(fb_set_bar(dv, 0, FB_BAR_MEM32, 0x1000, 0), 0);
	ax_pci_set_ops(&ops);
	CHECK_EQ(ax_pci_probe_bars(&d), 0);
	fb_set_wmask(dv, 0x13, 1, 0x00);                 /* quirk: top address byte hardwired, readback will mismatch */
	struct ax_pci_window w = { .mem_base = 0xFE001000ull, .mem_limit = 0xFF000000ull };
	int r = ax_pci_assign_bars(&d, &w);
	CHECK_EQ(r, -1);
	CHECK_EQ(w.mem_base, 0xFE001000ull);             /* cursor rolled back: fine */
	/* the BAR must not be left claiming an address the allocator considers free */
	CHECK_EQ(fb_peek(dv, 0x10, 4) & ~0xFu, 0u);      /* FAILS if the stale 0x1000 stays programmed */
	return FBT_END();
}
