/* SPDX-License-Identifier: GPL-3.0-only */
/* Legacy 8259 PIC: remap, mask-off, spurious IRQ handling. Owner: L04-W04 (T006). */
#ifndef AX_ARCH_X86_64_PIC_H
#define AX_ARCH_X86_64_PIC_H

#include <stdint.h>

struct ax_regs;

#define AX_PIC_VECTOR_BASE   32   /* master IRQ0..7 -> 32..39 */
#define AX_PIC_VECTOR_SLAVE  40   /* slave  IRQ8..15 -> 40..47 */
#define AX_PIC_SPURIOUS_MASTER (AX_PIC_VECTOR_BASE + 7)   /* 39 */
#define AX_PIC_SPURIOUS_SLAVE  (AX_PIC_VECTOR_SLAVE + 7)  /* 47 */

/* Remap both PICs to vectors 32..47, then mask every line. Safe to call once
 * early in boot with interrupts disabled. After this the 8259s deliver nothing
 * except possible spurious IRQ 7/15. Call before enabling the LAPIC/IOAPIC. */
void ax_pic_disable(void);

/* Returns 1 if `vector` (39 or 47) was a spurious IRQ and has been handled
 * (no EOI to the originating PIC, as required). Returns 0 if it was a real
 * IRQ from the PIC (which should not happen after ax_pic_disable). */
int ax_pic_handle_spurious(uint8_t vector);

/* Handler with the ax_irq_fn signature (ax/irq.h). Register it for vectors 39
 * and 47 once the IRQ dispatch table exists (after irq init):
 *   ax_irq_register_noeoi(AX_PIC_SPURIOUS_MASTER, ax_pic_spurious_irq, 0);
 *   ax_irq_register_noeoi(AX_PIC_SPURIOUS_SLAVE,  ax_pic_spurious_irq, 0);
 * Use the _noeoi variant (W10, irq.c): the dispatcher then skips ax_irq_eoi()
 * and the handler does the master-only EOI for IRQ15 itself. */
void ax_pic_spurious_irq(struct ax_regs *regs, void *arg);

/* Number of spurious IRQs seen so far (for tests/diagnostics). */
uint64_t ax_pic_spurious_count(void);

#endif
