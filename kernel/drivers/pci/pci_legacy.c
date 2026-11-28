/* SPDX-License-Identifier: GPL-3.0-only */
/* pci_legacy.c - PCI configuration mechanism 1 (ports 0xCF8 / 0xCFC).
 * Owner: L01-W02. Contract: ax_pci_ops in ax/pci.h.
 *
 * Address register 0xCF8: bit31 enable | bus<<16 | dev<<11 | fn<<8 | (off & 0xFC).
 * Data is accessed at 0xCFC + (off & 3) with the access width itself, so an
 * 8/16-bit write is a real byte/word write. No read-modify-write anywhere
 * (Status has write-1-to-clear bits). Only segment 0 and offsets 0..255 are
 * reachable. Misaligned accesses (would straddle a dword) and invalid
 * dev/fn act like an absent device. The caller serialises accesses: the
 * CF8/CFC pair is not atomic, so this is for early single-CPU boot until a
 * lock exists. */
#include <ax/types.h>
#include <ax/pci.h>
#include "pci_legacy.h"

#define PCI_CFG_ADDR 0xCF8u
#define PCI_CFG_DATA 0xCFCu

#ifdef AX_PCI_LEGACY_MOCK_PORTS
/* Host build (MOCK): the test supplies the port layer. */
void mock_outb(u16 port, u8 v);
void mock_outw(u16 port, u16 v);
void mock_outl(u16 port, u32 v);
u8 mock_inb(u16 port);
u16 mock_inw(u16 port);
u32 mock_inl(u16 port);
static inline void pio_outb(u16 p, u8 v)  { mock_outb(p, v); }
static inline void pio_outw(u16 p, u16 v) { mock_outw(p, v); }
static inline void pio_outl(u16 p, u32 v) { mock_outl(p, v); }
static inline u8 pio_inb(u16 p)  { return mock_inb(p); }
static inline u16 pio_inw(u16 p) { return mock_inw(p); }
static inline u32 pio_inl(u16 p) { return mock_inl(p); }
#else
static inline void pio_outb(u16 p, u8 v)
{ __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(p)); }
static inline void pio_outw(u16 p, u16 v)
{ __asm__ volatile("outw %0, %1" : : "a"(v), "Nd"(p)); }
static inline void pio_outl(u16 p, u32 v)
{ __asm__ volatile("outl %0, %1" : : "a"(v), "Nd"(p)); }
static inline u8 pio_inb(u16 p)
{ u8 v; __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(p)); return v; }
static inline u16 pio_inw(u16 p)
{ u16 v; __asm__ volatile("inw %1, %0" : "=a"(v) : "Nd"(p)); return v; }
static inline u32 pio_inl(u16 p)
{ u32 v; __asm__ volatile("inl %1, %0" : "=a"(v) : "Nd"(p)); return v; }
#endif

static u32 ones(u8 width)
{
	return width == 1 ? 0xFFu : width == 2 ? 0xFFFFu : 0xFFFFFFFFu;
}

/* Returns false if the access cannot be expressed in mechanism 1. */
static bool legacy_ok(struct ax_pci_addr a, u16 off, u8 width)
{
	if (a.seg != 0 || a.dev > 31 || a.fn > 7)
		return false;
	if (width != 1 && width != 2 && width != 4)
		return false;
	if (off > 255 || (u16)(off & (width - 1)) != 0)
		return false;
	return true;
}

static void legacy_select(struct ax_pci_addr a, u16 off)
{
	pio_outl(PCI_CFG_ADDR, 0x80000000u | ((u32)a.bus << 16) |
		 ((u32)a.dev << 11) | ((u32)a.fn << 8) | (u32)(off & 0xFC));
}

static u32 legacy_read(void *ctx, struct ax_pci_addr a, u16 off, u8 width)
{
	u32 v;
	u16 port;

	(void)ctx;
	if (!legacy_ok(a, off, width))
		return ones(width);
	legacy_select(a, off);
	port = (u16)(PCI_CFG_DATA + (off & 3));
	if (width == 1)
		v = pio_inb(port);
	else if (width == 2)
		v = pio_inw(port);
	else
		v = pio_inl(port);
	return v;
}

static void legacy_write(void *ctx, struct ax_pci_addr a, u16 off, u8 width, u32 val)
{
	u16 port;

	(void)ctx;
	if (!legacy_ok(a, off, width))
		return;
	legacy_select(a, off);
	port = (u16)(PCI_CFG_DATA + (off & 3));
	if (width == 1)
		pio_outb(port, (u8)val);
	else if (width == 2)
		pio_outw(port, (u16)val);
	else
		pio_outl(port, val);
}

const struct ax_pci_ops ax_pci_legacy_ops = {
	.read = legacy_read,
	.write = legacy_write,
	.ctx = 0,
};

void ax_pci_legacy_register(void)
{
	ax_pci_set_ops(&ax_pci_legacy_ops);
}
