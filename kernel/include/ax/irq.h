/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/irq.h - interrupt dispatch, local APIC EOI, I/O APIC routing.
 * Owner: L04-W14. Implementations: irq.c (W10), lapic.c (W05), ioapic.c (W07). */
#ifndef AX_IRQ_H
#define AX_IRQ_H

#include <stdint.h>
#include <ax/cpu.h>
#include <ax/ioapic.h>   /* W07: ax_ioapic_route/mask/unmask, AX_IOAPIC_* flags */

#define AX_IRQ_VECTOR_MIN 32   /* 0..31 are CPU exceptions */
#define AX_IRQ_VECTOR_MAX 255

typedef void (*ax_irq_fn)(struct ax_regs *regs, void *arg);

/* Register fn for vector (32..255). 0 on success, -1 if out of range or taken. */
int ax_irq_register(uint8_t vector, ax_irq_fn fn, void *arg);
/* Like ax_irq_register but the dispatcher does NOT EOI afterwards (8259 spurious IRQs 39/47). */
int ax_irq_register_noeoi(uint8_t vector, ax_irq_fn fn, void *arg);
/* Return a free vector in 32..255 and reserve it, or -1 if none. */
int ax_irq_alloc_vector(void);
/* Signal end of interrupt to the local APIC. Call from the dispatcher. */
void ax_irq_eoi(void);
/* Frame-returning handler: returns the frame to resume (same pointer = no switch).
 * Used by the timer tick so the scheduler (L05) can switch threads. EOI is sent BEFORE the
 * handler runs and not after; a NULL return means "same frame". */
typedef struct ax_regs *(*ax_irq_frame_fn)(struct ax_regs *regs, void *arg);
int ax_irq_register_frame(uint8_t vector, ax_irq_frame_fn fn, void *arg);

/* Entry called by the common ISR stub (isr.S, W02) for vectors >= 32: runs the handler
 * (irq.c, W10), EOIs, and returns the frame the stub must iretq from. */
struct ax_regs *ax_irq_dispatch(struct ax_regs *regs);

/* ISA convenience API (irq.c, W10; uses ioapic.c and the MADT overrides).
 * ISA IRQ -> GSI via MADT override -> IOAPIC route + vector alloc + unmask.
 * handler runs with interrupts off; the dispatcher EOIs after it returns.
 * request returns 0 on success, -1 on error (bad irq, in use, no vector). */
int ax_irq_request_isa(unsigned isa_irq, void (*handler)(void *ctx), void *ctx);
void ax_irq_free_isa(unsigned isa_irq);

/* BSP local APIC id (lapic.c, W05). */
uint32_t ax_lapic_id(void);

#endif
