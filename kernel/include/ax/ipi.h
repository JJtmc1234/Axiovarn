/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/ipi.h - inter-processor interrupts (T034, L04-W05). Implementation: arch/x86_64/ipi.c.
 *
 * The vector for each kind is owned here and nowhere else:
 *   RESCHED         0xF0  ask a CPU to run its scheduler (wakeup, new ready thread)
 *   TLB_SHOOTDOWN   0xF1  flush stale translations
 *   CALL_FUNCTION   0xF2  run a function on a CPU (ax_smp_run_on, later)
 *   STOP            0xF3  halt this CPU (panic, shutdown)
 * 0xFF is the LAPIC spurious vector, the LAPIC timer takes a vector from ax_irq_alloc_vector()
 * (0x30 upward); ax_ipi_init() fails if any IPI vector is already taken.
 *
 * Handlers are FRAME-returning like ax_irq_register_frame: the dispatcher sends the LAPIC EOI
 * BEFORE calling the handler, which runs with IF=0 and returns the frame to resume (the same
 * pointer or NULL = no switch). A RESCHED handler can therefore yield exactly like the timer
 * tick (kernel/sched/preempt.c). A kind with no handler is counted (ax_ipi_unhandled) and
 * dropped: no panic.
 *
 * CPU numbering: cpu index -> APIC id comes from a table filled with ax_ipi_set_apic_id()
 * (the MADT/percpu code calls it for each CPU, BSP included). Until it is set for a CPU,
 * sends to it fail with -1.
 *
 * Run status: fixed self-IPIs (test_ipi.c) and INIT+SIPI (W14's smp_online suite) have run on
 * QEMU. ax_ipi_send_others (shorthand OTHERS), NMI, SMI, lowest-priority, logical and ALL
 * have never been sent; they are host-tested against a fake LAPIC only.
 *
 * Needs ax_irq_init() and the LAPIC (ax_lapic_init) first. Not safe to call before them.
 */
#ifndef AX_IPI_H
#define AX_IPI_H

#include <stdint.h>
#include <ax/irq.h>   /* struct ax_regs via ax/cpu.h */

enum ax_ipi_kind {
	AX_IPI_RESCHED = 0,
	AX_IPI_TLB_SHOOTDOWN,
	AX_IPI_CALL_FUNCTION,
	AX_IPI_STOP,
	AX_IPI_NKINDS
};

#define AX_IPI_MAX_CPUS 256u

typedef struct ax_regs *(*ax_ipi_fn)(struct ax_regs *regs);

/* Reserve the vectors and install the dispatch trampolines. Idempotent. 0, or -1 if a vector
 * is already in use (nothing is left half-done: the ones reserved so far stay reserved). */
int ax_ipi_init(void);

/* Vector used for a kind, or -1 for a bad kind. */
int ax_ipi_vector(unsigned kind);

/* Record the APIC id of logical CPU `cpu`. 0, or -1 if cpu >= AX_IPI_MAX_CPUS. */
int ax_ipi_set_apic_id(unsigned cpu, uint32_t apic_id);

/* Install the handler for a kind. 0, or -1 if the kind is bad, fn is NULL, the kind already
 * has a handler, or ax_ipi_init() has not run. */
int ax_ipi_register(unsigned kind, ax_ipi_fn fn);
/* Remove it (kind goes back to counting and dropping). 0, or -1 if none was installed. */
int ax_ipi_unregister(unsigned kind);

/* Send kind to logical CPU `cpu` (may be the calling CPU: a self-IPI is delivered once IF=1).
 * 0, or -1 bad kind/unknown cpu/not initialised, -2 LAPIC send failed (see ax_lapic_ipi). */
int ax_ipi_send(unsigned cpu, unsigned kind);
/* Send kind to every CPU except the caller (hardware shorthand, no table needed). */
int ax_ipi_send_others(unsigned kind);

/* Counters since boot. received = IPIs of this kind taken, unhandled = of those, how many
 * found no handler and were dropped. */
uint64_t ax_ipi_received(unsigned kind);
uint64_t ax_ipi_unhandled(unsigned kind);

#endif
