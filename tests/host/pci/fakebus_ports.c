/* SPDX-License-Identifier: MIT */
/* MOCK: CF8/CFC port layer. See fakebus_ports.h. */
#include "fakebus_ports.h"

static struct fakebus *bus;
static struct ax_pci_ops ops;
static uint32_t cf8;
static unsigned nacc, nbad;

void fb_ports_attach(struct fakebus *fb) { bus = fb; ops = fb_ops_legacy(fb); cf8 = 0; nacc = nbad = 0; }
uint32_t fb_ports_cf8(void) { return cf8; }
unsigned fb_ports_count(void) { return nacc; }
unsigned fb_ports_bad(void) { return nbad; }

static int data_port(u16 p, int w, struct ax_pci_addr *a, u16 *off)
{
	unsigned n = p - 0xCFC;
	if (n + w > 4) { nbad++; return 0; }
	a->seg = 0;
	a->bus = (u8)(cf8 >> 16);
	a->dev = (u8)((cf8 >> 11) & 31);
	a->fn = (u8)((cf8 >> 8) & 7);
	*off = (u16)((cf8 & 0xFC) + n);
	return (cf8 & 0x80000000u) != 0;
}

static uint32_t in(u16 p, int w)
{
	struct ax_pci_addr a; u16 off;
	nacc++;
	if (p == 0xCF8) { if (w != 4) nbad++; return cf8; }
	if (p < 0xCFC || p > 0xCFF || !bus) return w == 1 ? 0xFF : w == 2 ? 0xFFFF : 0xFFFFFFFFu;
	if (!data_port(p, w, &a, &off)) return w == 1 ? 0xFF : w == 2 ? 0xFFFF : 0xFFFFFFFFu;
	return ops.read(ops.ctx, a, off, (u8)w);
}

static void out(u16 p, int w, uint32_t v)
{
	struct ax_pci_addr a; u16 off;
	nacc++;
	if (p == 0xCF8) { if (w != 4) nbad++; else cf8 = v; return; }
	if (p < 0xCFC || p > 0xCFF || !bus) return;
	if (data_port(p, w, &a, &off))
		ops.write(ops.ctx, a, off, (u8)w, v);
}

u8 mock_inb(u16 p) { return (u8)in(p, 1); }
u16 mock_inw(u16 p) { return (u16)in(p, 2); }
u32 mock_inl(u16 p) { return in(p, 4); }
void mock_outb(u16 p, u8 v) { out(p, 1, v); }
void mock_outw(u16 p, u16 v) { out(p, 2, v); }
void mock_outl(u16 p, u32 v) { out(p, 4, v); }
