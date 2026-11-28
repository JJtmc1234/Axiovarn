/* SPDX-License-Identifier: GPL-3.0-only */
/* Local APIC driver interface (T006, L04-W05). Arch private: kernel/arch/x86_64. */
#ifndef AX_ARCH_X86_64_LAPIC_H
#define AX_ARCH_X86_64_LAPIC_H

#include <stdint.h>
#include <stdbool.h>

/* Register offsets (xAPIC MMIO byte offsets). x2APIC MSR = 0x800 + (off >> 4). */
#define LAPIC_REG_ID        0x020
#define LAPIC_REG_VER       0x030
#define LAPIC_REG_TPR       0x080
#define LAPIC_REG_EOI       0x0B0
#define LAPIC_REG_LDR       0x0D0
#define LAPIC_REG_DFR       0x0E0   /* xAPIC only */
#define LAPIC_REG_SVR       0x0F0
#define LAPIC_REG_ESR       0x280
#define LAPIC_REG_LVT_CMCI  0x2F0
#define LAPIC_REG_ICR_LO    0x300
#define LAPIC_REG_ICR_HI    0x310   /* xAPIC only; x2APIC ICR is one 64-bit MSR at 0x830 */
#define LAPIC_REG_LVT_TIMER 0x320
#define LAPIC_REG_LVT_THERM 0x330
#define LAPIC_REG_LVT_PERF  0x340
#define LAPIC_REG_LVT_LINT0 0x350
#define LAPIC_REG_LVT_LINT1 0x360
#define LAPIC_REG_LVT_ERROR 0x370
#define LAPIC_REG_TIMER_INIT 0x380
#define LAPIC_REG_TIMER_CUR  0x390
#define LAPIC_REG_TIMER_DIV  0x3E0

/* Short aliases used by the LAPIC timer driver (W08). */
#define LAPIC_LVT_TIMER   LAPIC_REG_LVT_TIMER
#define LAPIC_TIMER_INIT  LAPIC_REG_TIMER_INIT
#define LAPIC_TIMER_CUR   LAPIC_REG_TIMER_CUR
#define LAPIC_TIMER_DIV   LAPIC_REG_TIMER_DIV

#define LAPIC_LVT_MASKED    (1u << 16)
#define LAPIC_LVT_NMI       (4u << 8)
#define LAPIC_SVR_ENABLE    (1u << 8)
#define LAPIC_SPURIOUS_VECTOR 0xFF

/* lapic_init flags */
#define LAPIC_INIT_FORCE_XAPIC (1u << 0)  /* never switch to x2APIC mode */

/*
 * BSP: discover and enable the LAPIC.
 *   hhdm_offset  unused (Limine HHDM does not map MMIO); kept for the entry-point signature.
 *   madt_phys    LAPIC physical base from the MADT (incl. 64-bit override entry),
 *                or 0 to use the IA32_APIC_BASE MSR value.
 *   flags        LAPIC_INIT_*.
 * Returns 0 on success; -1 no LAPIC, -2 no base address, -3 xAPIC needed but ax_mmio_map()
 * is missing or failed (x2APIC is preferred and needs no mapping).
 * Calls lapic_enable_this_cpu() for the BSP.
 */
int  lapic_init(uint64_t hhdm_offset, uint64_t madt_phys, uint32_t flags);

/* Per CPU: enable the LAPIC of the calling CPU (APs call this after lapic_init). */
void lapic_enable_this_cpu(void);

bool     lapic_is_x2apic(void);
uint32_t lapic_id(void);                  /* APIC id of the calling CPU */
uint32_t lapic_version(void);
uint64_t lapic_phys_base(void);           /* physical base in use (0 in x2APIC mode) */

/* Raw register access for sibling drivers (LAPIC timer, IPIs). off = LAPIC_REG_*. */
uint32_t lapic_read(uint32_t off);
void     lapic_write(uint32_t off, uint32_t val);

/* Send an IPI (T034). mode = AX_ICR_MODE_*, flags = AX_ICR_* (lapic_icr.h; a plain fixed IPI
 * is AX_ICR_LEVEL_ASSERT). 0 ok, -1 invalid request, -2 LAPIC not ready, -3 xAPIC busy timeout.
 * Use this, not lapic_write(), for the ICR: in x2APIC mode the ICR is one 64-bit MSR and
 * lapic_write(LAPIC_REG_ICR_HI) would address a nonexistent MSR (#GP). */
int ax_lapic_ipi(uint32_t dest_apic_id, uint8_t vector, unsigned mode, uint32_t flags);

/* Program LINT0/LINT1 as NMI; flags are the MADT NMI flags (bit1 active low, bit3 level). */
void lapic_set_nmi(uint8_t lint, uint16_t madt_flags);

/* Spurious interrupt count (spurious vector handler must NOT send EOI). */
void     lapic_spurious_note(void);
uint64_t lapic_spurious_count(void);

#endif
