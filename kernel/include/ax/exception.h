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

/* USER FAULT HOOK (L04-W02, for the process kill). A fault raised by RING-3 code must not panic the kernel.
 *
 *   int ax_exception_user_fault_hook(struct ax_regs *frame, uint64_t vector, uint64_t err, uint64_t cr2);
 *
 * A WEAK default in the kernel returns 0 ("not handled"), so with no strong definition linked every ring-3 fault panics exactly as
 * before (dump text unchanged). A strong definition replaces it.
 *
 * Called only when the faulting frame's CS has RPL 3 ((frame->cs & 3) == 3, decided from the saved CS) and the vector is one of
 * 0 #DE, 1 #DB, 3 #BP, 4 #OF, 5 #BR, 6 #UD, 7 #NM, 10 #TS, 11 #NP, 12 #SS, 13 #GP, 14 #PF, 16 #MF, 17 #AC, 19 #XM, 20 #VE, 21 #CP:
 * every synchronous exception ring-3 code can raise in 64-bit mode (a user-triggerable panic would be a denial of service for the
 * machine). Never for 2 NMI, 8 #DF, 18 #MC (machine events, IST stacks, they stay panic or paranoid paths), and never for a ring-0
 * fault of any vector. With no strong hook linked a ring-3 #BP is still logged and resumed and the other vectors panic, as before.
 * Suggested signal mapping (L05's choice): SIGTRAP 1 and 3; SIGSEGV 5, 10, 11, 12, 13, 14; SIGILL 6, 7; SIGFPE 0, 16, 19; SIGBUS 17.
 * For #PF the hook is reached only after the registered page-fault handler (COW, demand paging, fixup) has declined the fault;
 * `cr2` is the faulting address for vector 14 and 0 for the others. `err` is the CPU error code (0 for vectors without one).
 *
 * Environment: the kernel stack of the faulting CPU (RSP0), kernel GS (swapgs already done by the entry stub), IF as the CPU left it
 * (interrupt gate: 0), no lock held by the exception code. The faulting thread is `current`.
 *
 * Return value: 0 = not handled: the kernel panics as before. Nonzero = handled. The hook is expected NOT to return into ring 3 of
 * the faulting thread: it terminates the process and schedules away (it may never return at all). If it does return nonzero, the
 * exception code returns to the ISR stub at once and touches neither the frame nor any state; the stub then irets with whatever
 * frame the hook left, so a returning hook owns making that frame safe to resume.
 *
 * Recursion: a fault inside the hook is a ring-0 fault (CPL 0), is never routed, and panics. The hook must not take locks that
 * the faulting user code could have been holding (user code holds none) and must not allocate on a path that can fault. */
int ax_exception_user_fault_hook(struct ax_regs *frame, uint64_t vector, uint64_t err, uint64_t cr2);

/* Entry from the common ISR stub (W02) for vectors 0..31. */
void ax_exception_dispatch(struct ax_regs *r);

__attribute__((noreturn, format(printf, 2, 3)))
void ax_exception_panic(const struct ax_regs *r, const char *fmt, ...);

#endif
