/* SPDX-License-Identifier: GPL-3.0-only */
#include "pci_ecam.h"

#define REG_ID   0x00
#define REG_CMD  0x04
#define REG_BAR0 0x10
#define REG_BAR1 0x14
#define CMD_MEM  0x2u

uint32_t pci_ecam_off(unsigned bus, unsigned dev, unsigned fn, unsigned reg)
{
	if (bus > 255 || dev > 31 || fn > 7 || reg > 0xffc || (reg & 3))
		return UINT32_MAX;
	return ((uint32_t)bus << 20) | ((uint32_t)dev << 15) | ((uint32_t)fn << 12) | reg;
}

int64_t pci_find(const struct pci_cfg_ops *o, uint16_t vendor, uint16_t device)
{
	for (unsigned d = 0; d < 32; d++) {
		uint32_t off = pci_ecam_off(0, d, 0, REG_ID);
		if (o->rd(o->ctx, off) == (((uint32_t)device << 16) | vendor))
			return off;
	}
	return PCI_ERR_NODEV;
}

int pci_bar0_assign(const struct pci_cfg_ops *o, uint32_t cfg, uint64_t win_base,
		    uint64_t win_size, uint64_t *addr, uint64_t *size)
{
	uint32_t lo0, hi0 = 0, lo, hi = 0, cmd;
	uint64_t mask, sz, a;
	int is64;

	if (!addr || !size || (cfg & 0xfff) || cfg > 0x0fffffffu - 0x1000u)
		return PCI_ERR_ARG;
	lo0 = o->rd(o->ctx, cfg + REG_BAR0);
	if (lo0 & 1)
		return PCI_ERR_BAR;                       /* I/O BAR */
	is64 = ((lo0 >> 1) & 3) == 2;
	if (((lo0 >> 1) & 3) == 1 || ((lo0 >> 1) & 3) == 3)
		return PCI_ERR_BAR;                       /* below-1MiB / reserved type */
	/* decoding must be off while sizing */
	cmd = o->rd(o->ctx, cfg + REG_CMD) & 0xffffu;
	o->wr(o->ctx, cfg + REG_CMD, cmd & ~CMD_MEM);
	o->wr(o->ctx, cfg + REG_BAR0, 0xffffffffu);
	lo = o->rd(o->ctx, cfg + REG_BAR0);
	o->wr(o->ctx, cfg + REG_BAR0, lo0);
	mask = lo & ~0xfu;
	if (is64) {
		hi0 = o->rd(o->ctx, cfg + REG_BAR1);
		o->wr(o->ctx, cfg + REG_BAR1, 0xffffffffu);
		hi = o->rd(o->ctx, cfg + REG_BAR1);
		o->wr(o->ctx, cfg + REG_BAR1, hi0);
		mask |= (uint64_t)hi << 32;
	} else {
		mask |= 0xffffffff00000000ull;
	}
	sz = ~mask + 1;
	if (mask == 0xffffffff00000000ull || sz == 0 || (sz & (sz - 1)) || sz < 16 ||
	    win_size < sz || win_base + win_size < win_base)
		goto bad;
	a = (win_base + sz - 1) & ~(sz - 1);
	if (a + sz < a || a + sz > win_base + win_size || (!is64 && a + sz > 0x100000000ull))
		goto bad;
	o->wr(o->ctx, cfg + REG_BAR0, (uint32_t)a | (lo0 & 0xfu));
	if (is64)
		o->wr(o->ctx, cfg + REG_BAR1, (uint32_t)(a >> 32));
	o->wr(o->ctx, cfg + REG_CMD, cmd | CMD_MEM);
	*addr = a;
	*size = sz;
	return 0;
bad:
	o->wr(o->ctx, cfg + REG_CMD, cmd);   /* BARs already restored above */
	return PCI_ERR_BAR;
}
