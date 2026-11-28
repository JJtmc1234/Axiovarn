/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * lapic_icr.h - pure encoder for the Local APIC Interrupt Command Register (T034, L04-W05).
 * No hardware access: host-testable (tests/host/test_ipi.c). ax_lapic_ipi() in lapic.c sends
 * what this builds.
 *
 * FROM MEMORY, UNVERIFIED AGAINST THE MANUAL. HARDWARE-RUN STATUS: only a fixed-mode
 * self-IPI (shorthand SELF and plain physical destination, level assert) has run on a LAPIC
 * (QEMU KVM/TCG). INIT, SIPI, NMI, SMI, lowest priority, logical destination, shorthand
 * ALL/OTHERS and level de-assert are encoded to the layout below but have NEVER been
 * sent to a LAPIC. Treat them as untested until an AP bring-up exercises them.
 *
 * Bit layout, from MEMORY of Intel SDM Vol. 3A ch. 10 "Interrupt Command Register (ICR)"
 * (section 10.6.1) and the x2APIC ICR description (section 10.12.9). The SDM was NOT
 * available on this machine, so nothing here was checked against the manual text. What
 * has been checked is only what QEMU/KVM accepts at run time (fixed, self shorthand, level
 * assert; see test_ipi.c). Low 32 bits (ICR_LO):
 *   7:0    vector            (for SIPI: start page, address = vector << 12)
 *   10:8   delivery mode     000 fixed, 001 lowest priority, 010 SMI, 100 NMI, 101 INIT,
 *                            110 start-up (SIPI); 011 and 111 reserved
 *   11     destination mode  0 physical, 1 logical
 *   12     delivery status   read-only (xAPIC only; absent in x2APIC)
 *   13     reserved
 *   14     level             1 assert. 0 only for the INIT level de-assert
 *   15     trigger mode      0 edge, 1 level
 *   17:16  reserved
 *   19:18  destination shorthand  00 none, 01 self, 10 all including self, 11 all excluding self
 *   31:20  reserved
 * High half:
 *   xAPIC   ICR_HI (offset 0x310) bits 31:24 = 8-bit destination APIC id
 *   x2APIC  one 64-bit MSR 0x830, bits 63:32 = 32-bit destination APIC id
 * xAPIC: write ICR_HI first, then ICR_LO; the ICR_LO write sends the IPI.
 */
#ifndef AX_ARCH_X86_64_LAPIC_ICR_H
#define AX_ARCH_X86_64_LAPIC_ICR_H

#include <stdint.h>

/* Delivery modes (the 3-bit field value, not shifted). */
#define AX_ICR_MODE_FIXED   0u
#define AX_ICR_MODE_LOWEST  1u
#define AX_ICR_MODE_SMI     2u
#define AX_ICR_MODE_NMI     4u
#define AX_ICR_MODE_INIT    5u
#define AX_ICR_MODE_SIPI    6u

/* Flags: already in their ICR_LO bit positions, OR them together. */
#define AX_ICR_DEST_LOGICAL (1u << 11)
#define AX_ICR_LEVEL_ASSERT (1u << 14)
#define AX_ICR_TRIG_LEVEL   (1u << 15)
#define AX_ICR_SH_NONE      (0u << 18)
#define AX_ICR_SH_SELF      (1u << 18)
#define AX_ICR_SH_ALL       (2u << 18)   /* all CPUs including self */
#define AX_ICR_SH_OTHERS    (3u << 18)   /* all CPUs excluding self */
#define AX_ICR_SH_MASK      (3u << 18)
#define AX_ICR_FLAGS_VALID  (AX_ICR_DEST_LOGICAL | AX_ICR_LEVEL_ASSERT | AX_ICR_TRIG_LEVEL | AX_ICR_SH_MASK)

#define AX_ICR_DELIVS       (1u << 12)   /* delivery status, xAPIC read-only: 1 = send pending */

struct ax_icr {
	uint32_t lo;   /* ICR_LO image */
	uint32_t hi;   /* xAPIC: ICR_HI image (dest << 24). x2APIC: 32-bit destination (MSR bits 63:32) */
};

/* 64-bit image for the x2APIC ICR MSR (0x830). */
static inline uint64_t ax_icr_x2apic_value(const struct ax_icr *i)
{
	return ((uint64_t)i->hi << 32) | i->lo;
}

/*
 * Build an ICR image. Returns 0, or -1 if the request is invalid:
 *   - mode is a reserved value (3, 7) or > 7
 *   - flags has a bit outside AX_ICR_FLAGS_VALID
 *   - level not asserted, unless mode is INIT with level trigger (the INIT level de-assert)
 *   - xAPIC and dest > 0xFF with no shorthand (the 8-bit field cannot hold it)
 * With a shorthand the destination is ignored by hardware and is encoded as 0.
 * INIT, SMI and NMI ignore the vector (INIT: the SDM wants 0 for compatibility), so the
 * vector is encoded as 0 for them. SIPI keeps it: it is the start page.
 */
static inline int ax_icr_encode(struct ax_icr *out, int x2apic, uint32_t dest, uint8_t vector,
				unsigned mode, uint32_t flags)
{
	if (mode > 7 || mode == 3 || mode == 7)
		return -1;
	if (flags & ~AX_ICR_FLAGS_VALID)
		return -1;
	if (!(flags & AX_ICR_LEVEL_ASSERT) &&
	    !(mode == AX_ICR_MODE_INIT && (flags & AX_ICR_TRIG_LEVEL)))
		return -1;
	int sh = (flags & AX_ICR_SH_MASK) != 0;
	if (!x2apic && !sh && dest > 0xFF)
		return -1;
	if (mode == AX_ICR_MODE_INIT || mode == AX_ICR_MODE_SMI || mode == AX_ICR_MODE_NMI)
		vector = 0;
	out->lo = (uint32_t)vector | (mode << 8) | flags;
	if (sh)
		out->hi = 0;
	else
		out->hi = x2apic ? dest : (dest << 24);
	return 0;
}

#endif
