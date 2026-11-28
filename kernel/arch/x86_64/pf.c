/* SPDX-License-Identifier: GPL-3.0-only */
/* #PF resolution: exception fixup (L05 table), then registered handler. L04-W03. */
#include <stdint.h>
#include <ax/cpu.h>
#include <ax/fixup.h>
#include <ax/pf.h>

#define AX_USER_TOP 0x0000800000000000ull   /* first non-user address */

static ax_pf_handler_fn pf_handler;

int ax_pf_register_handler(ax_pf_handler_fn h)
{
	if (!h) {
		pf_handler = 0;
		return 0;
	}
	if (pf_handler)
		return -EBUSY;
	pf_handler = h;
	return 0;
}

int ax_pf_handle(struct ax_regs *r)
{
	uint64_t addr = ax_read_cr2();
	uint32_t err = (uint32_t)r->error_code;

	/* 1. COW / demand paging. Runs first so kernel copies to lazily
	 *    mapped user memory fault the page in instead of failing. */
	if (pf_handler && pf_handler(addr, err, r) == 0)
		return 1;

	/* 2. Kernel-mode fault on a user address inside a fixup-covered
	 *    instruction: resume at the fixup, touching nothing else. */
	if ((r->cs & 3) == 0 && addr < AX_USER_TOP) {
		uint64_t fix = ax_fixup_lookup(r->rip);
		if (fix) {
			r->rip = fix;
			return 1;
		}
	}

	return 0;
}
