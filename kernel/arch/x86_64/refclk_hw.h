/* SPDX-License-Identifier: GPL-3.0-only */
/* Private hardware helpers for pit.c/tsc.c/hpet.c. Replace with ax/cpu.h once W14 lands it. */
#ifndef AX_REFCLK_HW_H
#define AX_REFCLK_HW_H
#include <stdint.h>
#include <stddef.h>

#ifdef AX_REFCLK_HOST_TEST
/* Host unit tests link a fake CPU/PIT model (tests/host/refclk/fake_hw.c). */
uint8_t rc_inb(uint16_t p);
void rc_outb(uint16_t p, uint8_t v);
void rc_cpuid(uint32_t leaf, uint32_t sub, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d);
uint64_t rc_rdtsc(void);
void rc_pause(void);
unsigned long rc_irq_save(void);
void rc_irq_restore(unsigned long f);
#else
static inline uint8_t rc_inb(uint16_t p) { uint8_t v; __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(p)); return v; }
static inline void rc_outb(uint16_t p, uint8_t v) { __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(p)); }
static inline void rc_cpuid(uint32_t leaf, uint32_t sub, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d)
{
	__asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(sub));
}
static inline uint64_t rc_rdtsc(void)
{
	uint32_t lo, hi;
	__asm__ volatile("lfence\n\trdtsc" : "=a"(lo), "=d"(hi) : : "memory");
	return ((uint64_t)hi << 32) | lo;
}
static inline void rc_pause(void) { __asm__ volatile("pause"); }
static inline unsigned long rc_irq_save(void)
{
	unsigned long f;
	__asm__ volatile("pushfq\n\tpopq %0\n\tcli" : "=r"(f) : : "memory");
	return f;
}
/* Re-enable interrupts only if they were enabled when saved (IF = bit 9). */
static inline void rc_irq_restore(unsigned long f)
{
	if (f & 0x200)
		__asm__ volatile("sti" : : : "memory");
}
#endif
#endif
