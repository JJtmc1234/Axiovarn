/* SPDX-License-Identifier: GPL-3.0-only */
/* Weak default of ax_exception_user_fault_hook (L04-W02): not handled, so today's panic dump follows unchanged. A strong definition
 * anywhere in the link (L05's process kill, or a test) replaces it. Contract: <ax/exception.h>. */
#include <ax/exception.h>

__attribute__((weak)) int ax_exception_user_fault_hook(struct ax_regs *frame, uint64_t vector, uint64_t err, uint64_t cr2)
{
	(void)frame; (void)vector; (void)err; (void)cr2;
	return 0;
}
