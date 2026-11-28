/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/refclk.h - reference clocks: PIT channel 2, TSC, HPET (L04-W09).
 *
 * Consumers: W08 (LAPIC timer calibration), W11 (time API).
 * Init order: after lapic/ioapic/irq, before lapic_timer. Needs only port I/O, CPUID and
 * rdtsc, so it also works with interrupts off. HPET is optional: the integration code
 * (arch_init) parses the ACPI "HPET" table with ax_hpet_parse_table(), maps the MMIO page
 * and calls ax_hpet_init() BEFORE ax_clock_init(). Without it the PIT is the reference. */
#ifndef AX_REFCLK_H
#define AX_REFCLK_H

#include <stdint.h>
#include <stddef.h>

/* PIT input clock, fixed by hardware. */
#define AX_PIT_HZ 1193182u

/* Calibrate the TSC (CPUID leaf 15h when valid, cross-checked against HPET or PIT ch2).
 * Returns 0 on success, -1 if no usable TSC frequency could be determined. Idempotent. */
int ax_clock_init(void);

/* TSC frequency in Hz, 0 if uncalibrated. */
uint64_t ax_tsc_hz(void);
/* CPUID 0x80000007 EDX bit 8. 0 if absent. */
int ax_tsc_invariant(void);
/* Serialized rdtsc. */
uint64_t ax_tsc_read(void);
/* How the TSC frequency was obtained: "cpuid15", "cpuid16", "hpet", "pit" or "none". */
const char *ax_tsc_source(void);

/* Monotonic nanoseconds, TSC based once calibrated. Without a TSC frequency (before ax_clock_init or
 * after a failed one) it is a synthetic clock that advances 1 us per call and by the requested time
 * in ax_refclk_delay_us: not real time, but bounded waits built on it always terminate. */
uint64_t ax_refclk_ns(void);
/* Busy wait. Uses the TSC once calibrated, the PIT before that (max ~50 ms per PIT window,
 * longer requests loop). Safe with interrupts on or off. */
void ax_refclk_delay_us(uint32_t us);

/* PIT channel 2 one-shot of `ticks` PIT cycles (1..65535, ~54.9 ms max).
 * Fills *tsc_delta with TSC cycles elapsed. Returns 0, or -1 on timeout (no PIT). */
int ax_pit_measure(uint32_t ticks, uint64_t *tsc_delta);
/* Busy wait for `us` microseconds on the PIT (<= 50000). Returns 0 or -1 on timeout. */
int ax_pit_wait_us(uint32_t us);

/* HPET. ax_hpet_parse_table: validate an ACPI HPET table, return the physical MMIO base.
 * ax_hpet_init: `mmio` is a mapped virtual address of the 1 KiB register block. */
int ax_hpet_parse_table(const void *table, size_t len, uint64_t *base_phys);
int ax_hpet_init(volatile void *mmio);
int ax_hpet_present(void);
uint64_t ax_hpet_hz(void);
uint64_t ax_hpet_read(void);

/* Pure helpers (no hardware access, unit tested on the host). */
uint64_t ax_tsc_hz_from_cpuid15(uint32_t eax, uint32_t ebx, uint32_t ecx);          /* 0 if not usable */
uint64_t ax_tsc_hz_from_ticks(uint64_t tsc_delta, uint64_t ref_ticks, uint64_t ref_hz);
uint64_t ax_cycles_to_ns(uint64_t cycles, uint64_t hz);                         /* no 128-bit math */
uint64_t ax_hpet_hz_from_cap(uint64_t cap);                                /* 0 if period invalid */

#endif
