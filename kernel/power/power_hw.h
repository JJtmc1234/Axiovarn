/* SPDX-License-Identifier: GPL-3.0-only */
/* power_hw.h - the only way power.c touches hardware, so host tests can record every access.
 * Real build: inline x86 port I/O, hlt, triple fault. With -DAX_POWER_MOCK_HW the test supplies
 * the pw_* functions (MOCK: records the exact sequence). Port I/O is not in ax/io.h (that header
 * is MMIO only), so the wrappers live here. L01-W02. */
#ifndef AX_POWER_HW_H
#define AX_POWER_HW_H

#include <ax/types.h>

#ifdef AX_POWER_MOCK_HW
void pw_outb(u16 port, u8 v);
void pw_outw(u16 port, u16 v);
u8   pw_inb(u16 port);
u16  pw_inw(u16 port);
void pw_mmio_write8(u64 phys, u8 v);      /* RESET_REG in memory space */
void pw_delay(void);                      /* one bounded delay unit (~1 us per real call) */
void pw_cli(void);
void pw_halt(void);                       /* mock: does not return normally (longjmp) */
void pw_triple_fault(void);               /* mock: does not return normally (longjmp) */
#else
#include <ax/mmio.h>
#include <ax/io.h>
#include <ax/cpu.h>     /* ax_inb/ax_outb/ax_cli/ax_hlt: byte port I/O and cpu ops already exist there */
/* cpu.h has no 16-bit port access, so only these two are local. */
static inline void pw_outw(u16 p, u16 v) { __asm__ volatile("outw %0, %1" : : "a"(v), "Nd"(p)); }
static inline u16 pw_inw(u16 p) { u16 v; __asm__ volatile("inw %1, %0" : "=a"(v) : "Nd"(p)); return v; }
static inline void pw_outb(u16 p, u8 v) { ax_outb(p, v); }
static inline u8 pw_inb(u16 p) { return ax_inb(p); }
static inline void pw_delay(void) { ax_outb(0x80, 0); }   /* ISA POST port: ~1 us per write */
static inline void pw_cli(void) { ax_cli(); }
static inline void pw_halt(void) { ax_hlt(); }
static inline void pw_mmio_write8(u64 phys, u8 v)
{
	void *p = ax_mmio_map(phys, 1);
	if (p)
		writeb(v, p);
}
static inline void pw_triple_fault(void)
{
	/* Load a zero-limit IDT, then raise an exception: no handler can be found, the CPU double
	 * faults, cannot deliver that either, and shuts down (reset on PC chipsets). */
	struct { u16 limit; u64 base; } __attribute__((packed)) idt = { 0, 0 };
	__asm__ volatile("cli; lidt %0; int3" : : "m"(idt) : "memory");
}
#endif

#endif
