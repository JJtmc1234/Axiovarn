/* SPDX-License-Identifier: MIT */
#include <ax/io.h>
u8  t_readb(const volatile void *p) { return readb(p); }
u16 t_readw(const volatile void *p) { return readw(p); }
u32 t_readl(const volatile void *p) { return readl(p); }
u64 t_readq(const volatile void *p) { return readq(p); }
void t_writeb(u8 v, volatile void *p)  { writeb(v, p); }
void t_writew(u16 v, volatile void *p) { writew(v, p); }
void t_writel(u32 v, volatile void *p) { writel(v, p); }
void t_writeq(u64 v, volatile void *p) { writeq(v, p); }
void t_wmb(void) { ax_io_wmb(); }
void t_rmb(void) { ax_io_rmb(); }

/* Behavioural shapes: every access must survive and keep program order. */
u32 two_reads(const volatile void *p) { u32 a = readl(p); u32 b = readl(p); return a + b; }
void two_writes(volatile void *p) { writel(1, p); writel(2, p); }
u32 store_write_load(u32 *ram, volatile void *p, const volatile void *q)
{
	*ram = 7;          /* ordinary store must stay before the register write */
	writel(5, p);
	u32 r = readl(q);  /* register read must stay after it */
	return r + *ram;   /* *ram must be reloaded (barrier), not constant folded */
}
