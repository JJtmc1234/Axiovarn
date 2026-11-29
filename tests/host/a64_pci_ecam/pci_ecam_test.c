/* SPDX-License-Identifier: GPL-3.0-only */
/* HOST-only test of kernel/arch/aarch64/pci_ecam.c. The fake config space is ONE exactly-sized heap
 * buffer (bus 0: 32 dev x 8 fn x 4 KiB = 1 MiB) so any access past it trips AddressSanitizer.
 * BAR0/BAR1 model: writing all-ones makes the next read return the size mask, like real hardware. */
#include "pci_ecam.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>

__attribute__((constructor)) static void no_core(void) { prctl(PR_SET_DUMPABLE, 0); }

#define BUS0_SIZE (32u * 8u * 4096u)
struct fake { uint8_t *cfg; uint32_t bar_off[2]; uint32_t mask[2]; int sizing[2]; };

static uint32_t get_(struct fake *f, uint32_t off) { uint32_t v; memcpy(&v, f->cfg + off, 4); return v; }

static uint32_t rd(void *c, uint32_t off)
{
	struct fake *f = c; uint32_t v;
	for (int i = 0; i < 2; i++)
		if (f->bar_off[i] && off == f->bar_off[i] && f->sizing[i]) return f->mask[i];
	memcpy(&v, f->cfg + off, 4);          /* off past the buffer end -> ASan */
	return v;
}
static void wr(void *c, uint32_t off, uint32_t v)
{
	struct fake *f = c;
	for (int i = 0; i < 2; i++)
		if (f->bar_off[i] && off == f->bar_off[i]) {
			f->sizing[i] = (v == 0xffffffffu);
			if (f->sizing[i]) return;
		}
	if ((off & 0xfff) == 4) {             /* command (RW) | status (write-1-to-clear) */
		uint32_t cur = get_(f, off);
		v = (v & 0xffffu) | ((cur >> 16) & ~(v >> 16)) << 16;
	}
	memcpy(f->cfg + off, &v, 4);
}
static void put(struct fake *f, uint32_t off, uint32_t v) { memcpy(f->cfg + off, &v, 4); }
static uint32_t get(struct fake *f, uint32_t off) { uint32_t v; memcpy(&v, f->cfg + off, 4); return v; }

static int pass, fail;
static void check(const char *n, int ok) { printf("AXV-TEST %s pci-ecam-host.%s\n", ok ? "PASS" : "FAIL", n); ok ? pass++ : fail++; }

/* device at `slot` with BAR0 of `size`; type bits: 0 = 32-bit mem, 4 = 64-bit mem, 1 = I/O */
static struct fake mk(unsigned slot, uint32_t size, uint32_t type)
{
	struct fake f = { calloc(BUS0_SIZE, 1), { 0, 0 }, { 0, 0 }, { 0, 0 } };
	uint32_t base = slot << 15;
	put(&f, 0, 0x00018086u);                                   /* host bridge at slot 0 */
	put(&f, base + 0, 0x00111b36u);
	put(&f, base + 4, 0x00100000u);                            /* status has a bit set: must survive */
	put(&f, base + 0x10, type);
	f.bar_off[0] = base + 0x10; f.mask[0] = size ? (~(size - 1) & ~0xfu) | type : type;
	if (type == 4) { f.bar_off[1] = base + 0x14; f.mask[1] = 0xffffffffu; }
	return f;
}

int main(void)
{
	uint64_t a = 0, s = 0;
	struct fake f; struct pci_cfg_ops o; int64_t c;
	printf("AXV-TEST BEGIN pci-ecam-host\n# HOST only: x86-64 host, ASan+UBSan\n");

	check("off_basic", pci_ecam_off(0, 1, 0, 0) == 0x8000 && pci_ecam_off(255, 31, 7, 0xffc) == 0x0ffffffcu);
	check("off_rejects", pci_ecam_off(256, 0, 0, 0) == UINT32_MAX && pci_ecam_off(0, 32, 0, 0) == UINT32_MAX &&
	      pci_ecam_off(0, 0, 8, 0) == UINT32_MAX && pci_ecam_off(0, 0, 0, 0x1000) == UINT32_MAX &&
	      pci_ecam_off(0, 0, 0, 2) == UINT32_MAX);

	f = mk(1, 16, 0); o = (struct pci_cfg_ops){ rd, wr, &f };
	c = pci_find(&o, 0x1b36, 0x0011);
	check("find_slot1", c == 0x8000);
	check("find_wrong_id", pci_find(&o, 0x1b36, 0x0012) == PCI_ERR_NODEV);
	check("assign_32bit_16B", pci_bar0_assign(&o, 0x8000, 0x10000000ull, 0x2eff0000ull, &a, &s) == 0 &&
	      a == 0x10000000ull && s == 16 && get(&f, 0x8010) == 0x10000000u);
	check("cmd_mem_set_status_kept", get(&f, 0x8004) == 0x00100002u);
	free(f.cfg);

	f = mk(31, 16, 0); o.ctx = &f;
	check("find_slot31", pci_find(&o, 0x1b36, 0x0011) == (31 << 15));
	check("assign_window_unaligned", pci_bar0_assign(&o, 31 << 15, 0x10000008ull, 0x1000, &a, &s) == 0 && a == 0x10000010ull);
	free(f.cfg);

	f = mk(2, 0x2000, 4); o.ctx = &f;
	check("assign_64bit_8K_high", pci_bar0_assign(&o, 2 << 15, 0x8000000000ull, 0x8000000000ull, &a, &s) == 0 &&
	      a == 0x8000000000ull && s == 0x2000 && get(&f, (2 << 15) + 0x10) == 4 && get(&f, (2 << 15) + 0x14) == 0x80);
	free(f.cfg);

	f = mk(1, 16, 1); o.ctx = &f;
	check("io_bar_rejected", pci_bar0_assign(&o, 0x8000, 0x10000000ull, 0x1000, &a, &s) == PCI_ERR_BAR);
	free(f.cfg);
	f = mk(1, 0, 0); o.ctx = &f;
	check("size_zero_bar_rejected", pci_bar0_assign(&o, 0x8000, 0x10000000ull, 0x1000, &a, &s) == PCI_ERR_BAR);
	free(f.cfg);
	f = mk(1, 0x1000, 0); o.ctx = &f;
	check("window_too_small_restores", pci_bar0_assign(&o, 0x8000, 0x10000000ull, 0x800, &a, &s) == PCI_ERR_BAR &&
	      get(&f, 0x8010) == 0 && get(&f, 0x8004) == 0x00100000u);
	check("32bit_bar_above_4G_rejected", pci_bar0_assign(&o, 0x8000, 0x100000000ull, 0x2000, &a, &s) == PCI_ERR_BAR);
	check("cfg_unaligned_rejected", pci_bar0_assign(&o, 0x8004, 0x10000000ull, 0x1000, &a, &s) == PCI_ERR_ARG);
	check("null_out_rejected", pci_bar0_assign(&o, 0x8000, 0x10000000ull, 0x1000, NULL, &s) == PCI_ERR_ARG);
	free(f.cfg);

	f = mk(1, 16, 0); o.ctx = &f; memset(f.cfg + 0x8000, 0, 4);
	check("find_empty_bus_nodev", pci_find(&o, 0x1b36, 0x0011) == PCI_ERR_NODEV);
	free(f.cfg);

	printf("AXV-TEST END pci-ecam-host pass=%d fail=%d skip=0\n", pass, fail);
	return fail != 0;
}
