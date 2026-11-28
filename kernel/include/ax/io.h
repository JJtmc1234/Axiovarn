/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/io.h - MMIO register accessors (T022, L01-W07).
 *
 * readb/readw/readl/readq and writeb/writew/writel/writeq access device registers
 * through pointers obtained from ax_mmio_map() (ax/mmio.h) or ax_pci_map_bar().
 *
 * Contract:
 *  - Exact width: each call is ONE load or store of 1/2/4/8 bytes. The compiler may not
 *    split, merge, widen, duplicate or elide it (volatile access). Registers whose reads
 *    or writes have side effects (PCI status W1C, doorbells, interrupt acks) depend on this.
 *  - Compiler barrier on both sides of every access, so the compiler never moves ordinary
 *    memory accesses across a register access (Linux readX/writeX do the same).
 *  - No CPU fence (mfence/sfence/lfence) is emitted, and none is needed, ONLY for
 *    memory mapped strongly uncached (UC), which is what ax_mmio_map guarantees
 *    (PWT|PCD = PAT index 3 = UC; PCD alone is index 2 = UC-, which MTRR/PAT
 *    can override to WC, so it is NOT enough for these accessors). On x86 (Intel SDM vol.3 11.3, 11.11 and 8.2;
 *    AMD APM vol.2 7.4) accesses to UC memory are not speculative, not combined, not
 *    reordered with respect to each other, and are not reordered with older stores
 *    (UC loads/stores are strongly ordered). Older write-back stores (e.g. a DMA
 *    descriptor in RAM) therefore become globally visible before a later UC doorbell
 *    store without any fence, thanks to x86-TSO plus UC ordering.
 *  - These accessors are NOT valid for write-combining (WC) or write-back mappings.
 *    For WC (framebuffers) or non-temporal stores use ax_io_wmb() explicitly.
 *  - readq/writeq are a single 8-byte mov. They are atomic only for naturally aligned
 *    addresses on a device that supports 64-bit register access; split 64-bit register
 *    pairs must be accessed as two readl/writel by the driver. Misaligned pointers are
 *    the caller's bug (x86 does not fault, but the access may split on the bus).
 *  - Pointers need not be checked for NULL; passing NULL from a failed ax_mmio_map is a bug.
 *
 * Barriers (for ordering that UC rules do not cover: WC/NT stores, device-visible
 * non-temporal data, or before reading data a device DMAed after an MMIO status read):
 *   ax_io_wmb(): all earlier stores (incl. WC and non-temporal) are visible before later stores.
 *   ax_io_rmb(): all earlier loads complete before later loads (lfence, also serialises
 *                speculation so a status read cannot be speculated past).
 * Both also act as compiler barriers.
 */
#ifndef AX_IO_H
#define AX_IO_H

#include <ax/types.h>

#if !defined(__x86_64__)
#error "ax/io.h: only x86-64 accessors are implemented"
#endif

#define AX_IO_CBARRIER() __asm__ volatile("" ::: "memory")

static inline u8 readb(const volatile void *addr)
{
	u8 v;
	AX_IO_CBARRIER();
	v = *(const volatile u8 *)addr;
	AX_IO_CBARRIER();
	return v;
}

static inline u16 readw(const volatile void *addr)
{
	u16 v;
	AX_IO_CBARRIER();
	v = *(const volatile u16 *)addr;
	AX_IO_CBARRIER();
	return v;
}

static inline u32 readl(const volatile void *addr)
{
	u32 v;
	AX_IO_CBARRIER();
	v = *(const volatile u32 *)addr;
	AX_IO_CBARRIER();
	return v;
}

static inline u64 readq(const volatile void *addr)
{
	u64 v;
	AX_IO_CBARRIER();
	v = *(const volatile u64 *)addr;
	AX_IO_CBARRIER();
	return v;
}

static inline void writeb(u8 v, volatile void *addr)
{
	AX_IO_CBARRIER();
	*(volatile u8 *)addr = v;
	AX_IO_CBARRIER();
}

static inline void writew(u16 v, volatile void *addr)
{
	AX_IO_CBARRIER();
	*(volatile u16 *)addr = v;
	AX_IO_CBARRIER();
}

static inline void writel(u32 v, volatile void *addr)
{
	AX_IO_CBARRIER();
	*(volatile u32 *)addr = v;
	AX_IO_CBARRIER();
}

static inline void writeq(u64 v, volatile void *addr)
{
	AX_IO_CBARRIER();
	*(volatile u64 *)addr = v;
	AX_IO_CBARRIER();
}

static inline void ax_io_wmb(void) { __asm__ volatile("sfence" ::: "memory"); }
static inline void ax_io_rmb(void) { __asm__ volatile("lfence" ::: "memory"); }

#endif
