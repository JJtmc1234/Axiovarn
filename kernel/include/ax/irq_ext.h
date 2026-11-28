/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/irq_ext.h - extra IRQ framework calls beyond ax/irq.h (irq.c, L04-W10).
 * All return 0 or -1. */
#ifndef AX_IRQ_EXT_H
#define AX_IRQ_EXT_H
#include <stdint.h>
#include <ax/irq.h>

/* Like ax_irq_register but several handlers may share the vector; every
 * handler on it must be registered shared. Run in registration order. */
int ax_irq_register_shared(uint8_t vector, ax_irq_fn fn, void *arg);
int ax_irq_unregister(uint8_t vector, ax_irq_fn fn, void *arg);
/* Release a vector from ax_irq_alloc_vector that was never registered. */
int ax_irq_free_vector(uint8_t vector);
/* Keep a vector away from the allocator and from plain registration. */
void ax_irq_init(void);   /* also in arch_internal.h (W14) */
int ax_irq_reserve(uint8_t vector);
uint64_t ax_irq_count(uint8_t vector);      /* dispatches seen */
uint64_t ax_irq_unhandled(uint8_t vector);  /* dispatched with no handler */
/* Frame-returning hook (scheduler tick). The dispatcher EOIs first, then calls
 * fn with IF=0; fn returns the frame to resume (NULL = same frame). Needs
 * `struct ax_regs *ax_irq_dispatch(struct ax_regs *)` in ax/irq.h (W14). */
typedef struct ax_regs *(*ax_irq_frame_fn)(struct ax_regs *regs, void *arg);
int ax_irq_register_frame(uint8_t vector, ax_irq_frame_fn fn, void *arg);
#endif
