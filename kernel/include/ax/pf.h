/* SPDX-License-Identifier: GPL-3.0-only */
/* Page-fault path. Owner: L04-W03. The typedef and ax_pf_register_handler
 * match ax/paging.h (W06); the declarations are identical so including both
 * is fine. */
#ifndef AX_PF_H
#define AX_PF_H

#include <stdint.h>
#include <ax/cpu.h>

#ifndef EBUSY
#define EBUSY 16
#endif

/* Page-fault error code bits (hardware). */
#define AX_PF_PRESENT (1u << 0)   /* 1 = protection violation, 0 = not present */
#define AX_PF_WRITE   (1u << 1)
#define AX_PF_USER    (1u << 2)   /* fault came from CPL 3 */
#define AX_PF_RSVD    (1u << 3)
#define AX_PF_INSTR   (1u << 4)

typedef int (*ax_pf_handler_fn)(uint64_t addr, uint32_t err, struct ax_regs *regs);

/* One handler (COW, demand paging). 0 on success, -EBUSY if one is set.
 * Pass NULL to unregister (always 0). */
int ax_pf_register_handler(ax_pf_handler_fn h);

/* Called by ax_exception_dispatch for vector 14. Returns 1 if the fault was
 * resolved (resume), 0 if not (caller dumps and panics). Order:
 *   1. registered handler returns 0      -> resolved, retry instruction
 *      (first, so kernel copies to demand-paged user memory work)
 *   2. fault in kernel mode (cs&3==0), CR2 < 0x0000800000000000 and RIP in
 *      L05-W12's fixup table (ax/fixup.h) -> rip = fixup, NO other register
 *      touched (copy primitives detect the fault from their residual rcx)
 *   3. otherwise                         -> not resolved
 */
int ax_pf_handle(struct ax_regs *r);

#endif
