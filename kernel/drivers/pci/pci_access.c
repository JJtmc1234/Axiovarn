/* SPDX-License-Identifier: GPL-3.0-only */
/* pci_access.c - PCI config-space backend registry and width helpers.
 * Owner: L01-W02. Contract: ax_pci_ops in ax/pci.h.
 *
 * One backend (legacy ports or ECAM) is active at a time. All accesses are
 * true width and never read-modify-write: the Status register has
 * write-1-to-clear bits, so a widened write would clear bits by accident.
 * A missing backend behaves like an absent device: reads give all-ones for
 * the width, writes are dropped. */
#include <ax/types.h>
#include <ax/pci.h>
#include <ax/pci_ids.h>

static struct ax_pci_ops g_ops;
static bool g_have_ops;

void ax_pci_set_ops(const struct ax_pci_ops *ops)
{
	if (!ops || !ops->read || !ops->write) {
		g_have_ops = false;
		g_ops.read = 0;
		g_ops.write = 0;
		g_ops.ctx = 0;
		return;
	}
	g_ops = *ops;
	g_have_ops = true;
}

static u32 pci_rd(struct ax_pci_addr a, u16 off, u8 width)
{
	if (!g_have_ops)
		return width == 1 ? 0xFFu : width == 2 ? 0xFFFFu : 0xFFFFFFFFu;
	return g_ops.read(g_ops.ctx, a, off, width);
}

static void pci_wr(struct ax_pci_addr a, u16 off, u8 width, u32 val)
{
	if (g_have_ops)
		g_ops.write(g_ops.ctx, a, off, width, val);
}

u8 ax_pci_read8(struct ax_pci_addr a, u16 off)  { return (u8)pci_rd(a, off, 1); }
u16 ax_pci_read16(struct ax_pci_addr a, u16 off) { return (u16)pci_rd(a, off, 2); }
u32 ax_pci_read32(struct ax_pci_addr a, u16 off) { return pci_rd(a, off, 4); }

void ax_pci_write8(struct ax_pci_addr a, u16 off, u8 v)   { pci_wr(a, off, 1, v); }
void ax_pci_write16(struct ax_pci_addr a, u16 off, u16 v) { pci_wr(a, off, 2, v); }
void ax_pci_write32(struct ax_pci_addr a, u16 off, u32 v) { pci_wr(a, off, 4, v); }

/* ---- Command register enable/disable -----------------------------------------------------
 * 16-bit read and 16-bit write at 0x04 only. A 32-bit write at 0x04 would also write the
 * Status register (0x06), which has write-1-to-clear bits. */
#define PCI_CMD_OFF   0x04u
/* INTx Disable (bit 10) is deliberately excluded until MSI/MSI-X programming is a scoped task; do not add it by accident. */
#define PCI_CMD_ALLOW (AX_PCI_CMD_IO | AX_PCI_CMD_MEM | AX_PCI_CMD_MASTER)

/* Returns 0 if the bits took effect, -1 for bad arguments, an absent device, or read-back mismatch. */
static int pci_cmd_change(const struct ax_pci_dev *d, u16 bits, bool set)
{
	u16 old, want, now;

	if (!d || bits == 0 || (bits & (u16)~PCI_CMD_ALLOW))
		return -1;
	old = ax_pci_read16(d->addr, PCI_CMD_OFF);
	if (old == 0xFFFFu)   /* device absent (all-ones); a real Command never reads all-ones */
		return -1;
	want = set ? (u16)(old | bits) : (u16)(old & (u16)~bits);
	if (want != old)
		ax_pci_write16(d->addr, PCI_CMD_OFF, want);
	now = ax_pci_read16(d->addr, PCI_CMD_OFF);
	if (now == 0xFFFFu)
		return -1;
	if (set ? ((now & bits) != bits) : ((now & bits) != 0))
		return -1;
	return 0;
}

int ax_pci_enable(const struct ax_pci_dev *d, u16 command_bits)
{
	return pci_cmd_change(d, command_bits, true);
}

int ax_pci_disable(const struct ax_pci_dev *d, u16 command_bits)
{
	return pci_cmd_change(d, command_bits, false);
}
