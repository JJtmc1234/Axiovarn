/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/fixup.h - exception fixup table for fault-safe user copies (T008, L05-W12).
 *
 * A kernel instruction that may fault on a user address registers {rip, fixup} in section
 * "ax_fixup" (use AX_FIXUP_ENTRY in inline asm). L04's #PF handler, for a fault taken in ring 0:
 *     uint64_t fix = ax_fixup_lookup(regs->rip);
 *     if (fix && cr2 < AX_USER_TOP) { regs->rip = fix; return; }   // resume; touch NO other register
 *     panic(...)                                                    // a real kernel bug
 * The handler must not touch anything else. Fault_rip is the address of the faulting instruction
 * (what the CPU pushes), which for `rep movsb` is the rep instruction itself.
 * Resuming at `fixup` is all the handler does: the copy primitives detect the fault from their own
 * residual byte count (rcx != 0), so the handler must NOT write rax or any other register: the
 * compiler may be holding live values there. Linker note: needs no KEEP today (no --gc-sections);
 * if the kernel link ever adds --gc-sections, add KEEP(*(ax_fixup)) to linker.ld (L06). */
#ifndef AX_FIXUP_H
#define AX_FIXUP_H
#include <stdint.h>

/* Agreed with L04 via L05: field names rip/fixup, section "ax_fixup", __start_ax_fixup/__stop_ax_fixup. */
struct ax_fixup { uint64_t rip, fixup; };

/* Pure lookup in [start, end). Returns fixup_rip or 0. Host testable. */
uint64_t ax_fixup_lookup_in(const struct ax_fixup *start, const struct ax_fixup *end, uint64_t rip);
/* Lookup in the linked table. */
uint64_t ax_fixup_lookup(uint64_t rip);

/* In inline asm: label `from` is the instruction that may fault, `to` where execution resumes. */
#define AX_FIXUP_ENTRY(from, to) \
	".pushsection ax_fixup,\"a\"\n\t.balign 8\n\t.quad " from ", " to "\n\t.popsection\n\t"

#endif
