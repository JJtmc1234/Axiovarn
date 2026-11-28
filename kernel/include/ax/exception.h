/* SPDX-License-Identifier: GPL-3.0-only */
/* Exception handling interface. Owner: L04-W03. */
#ifndef AX_EXCEPTION_H
#define AX_EXCEPTION_H

#include <ax/cpu.h>

/* Per-vector hook for a CPU exception, vector 0..31.
 *
 *   int ax_exception_set_hook(unsigned vector, ax_exception_hook_fn fn);
 *
 * Returns 0 on success, -1 if vector >= 32. fn == NULL clears the hook.
 * Default: no hook. The hook runs first, with interrupts as the CPU left
 * them (gates are interrupt gates, so IF=0), on the faulting stack.
 *
 * Hook return value:
 *   nonzero = handled. The dispatcher returns, the ISR stub iretq's with
 *             the regs as the hook left them, so the hook may modify
 *             r->rip (e.g. rip += 2 to skip ud2). No panic, no dump.
 *   zero    = not handled. Default handling follows: #BP (3) logs and
 *             resumes, every other vector dumps registers and panics.
 */
typedef int (*ax_exception_hook_fn)(struct ax_regs *r);

int ax_exception_set_hook(unsigned vector, ax_exception_hook_fn fn);
const char *ax_exception_name(unsigned vector);
void ax_dump_regs(const struct ax_regs *r);

/* Entry from the common ISR stub (W02) for vectors 0..31. */
void ax_exception_dispatch(struct ax_regs *r);

__attribute__((noreturn, format(printf, 2, 3)))
void ax_exception_panic(const struct ax_regs *r, const char *fmt, ...);

#endif
