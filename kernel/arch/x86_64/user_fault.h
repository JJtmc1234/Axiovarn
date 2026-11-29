/* SPDX-License-Identifier: GPL-3.0-only */
/* user_fault.h - the pure decision part of ax_exception_user_fault_hook (L04-W02). stdint only, so tests/host/user_fault builds it
 * unchanged. The hook's contract is documented in <ax/exception.h>.
 *
 * ROUTING (decision of L04, 2026-11-29): any user-triggerable kernel panic is a denial of service for the whole machine, so EVERY
 * synchronous exception ring-3 code can raise in 64-bit mode is offered to the hook:
 *   0 #DE  1 #DB (TF is kept in user RFLAGS)  3 #BP (int3)  4 #OF  5 #BR  6 #UD  7 #NM  10 #TS  11 #NP  12 #SS  13 #GP
 *   14 #PF (after ax_pf_handle declined it)  16 #MF  17 #AC  19 #XM  20 #VE  21 #CP
 * NOT routed: 2 NMI, 8 #DF, 18 #MC (asynchronous or fatal machine events, not caused by the instruction stream; they run on IST
 * stacks and stay panic-or-paranoid paths, see gsnmi), and the vectors the CPU does not raise for 64-bit ring 3 (9, 15, 22..31).
 * With no strong hook linked the weak default says "not handled", so a ring-3 #BP is still logged and resumed and every other
 * ring-3 fault still panics, exactly as before. A ring-0 #DB/#BP/anything is never routed (CPL comes from the saved CS of the
 * faulting frame, (cs & 3) == 3, never from a flag). The table is one const array, ax_uf_routed[], so it can be audited. */
#ifndef AX_ARCH_USER_FAULT_H
#define AX_ARCH_USER_FAULT_H

#include <stdint.h>

struct ax_regs;
typedef int (*ax_uf_hook_fn)(struct ax_regs *frame, uint64_t vector, uint64_t err, uint64_t cr2);
typedef uint64_t (*ax_uf_cr2_fn)(void);

/* Test mutants (tests/host/user_fault/run.sh builds each and expects the test to FAIL): all off in the kernel. */
#if defined(AX_UF_MUT_CPL_BIT)
#define AX_UF_CPL_MASK 4          /* wrong bit: tests bit 2 of CS (the TI bit) instead of the RPL */
#else
#define AX_UF_CPL_MASK 3
#endif

static inline int ax_uf_cpl3(uint64_t cs)
{
	return (cs & AX_UF_CPL_MASK) == AX_UF_CPL_MASK;
}

static const uint8_t ax_uf_routed[32] = {
	[0] = 1, [1] = 1, [3] = 1, [4] = 1, [5] = 1, [6] = 1, [7] = 1,
	[10] = 1, [11] = 1, [12] = 1, [13] = 1, [14] = 1,
	[16] = 1, [17] = 1, [19] = 1, [20] = 1, [21] = 1,
#if defined(AX_UF_MUT_ROUTE_DF)
	[8] = 1,
#endif
#if defined(AX_UF_MUT_ROUTE_NMI)
	[2] = 1,
#endif
#if defined(AX_UF_MUT_ROUTE_MC)
	[18] = 1,
#endif
};

static inline int ax_uf_vector_routed(uint64_t v)
{
	return v < 32 && ax_uf_routed[v];
}

/* 1 = the hook handled the fault: the caller returns at once and must not touch the frame (the hook arranged a schedule away; see
 * ax/exception.h). 0 = not handled or not routed: the caller continues with today's panic path. `rd_cr2` is called only for vector 14. */
static inline int ax_uf_dispatch(ax_uf_hook_fn hook, ax_uf_cr2_fn rd_cr2, struct ax_regs *frame, uint64_t cs, uint64_t vector, uint64_t err)
{
	if (!ax_uf_cpl3(cs) || !ax_uf_vector_routed(vector))
		return 0;
	int h = hook(frame, vector, err, vector == 14 ? rd_cr2() : 0);
#if defined(AX_UF_MUT_HANDLED_PANICS)
	(void)h;
	return 0;
#else
	return h != 0;
#endif
}

#endif
