/* SPDX-License-Identifier: GPL-3.0-only */
/* Fixup table lookup (T008, L05-W12). The table lives in section ax_fixup; the linker provides
 * __start_ax_fixup/__stop_ax_fixup for orphan sections whose name is a C identifier. */
#include <ax/fixup.h>

uint64_t ax_fixup_lookup_in(const struct ax_fixup *start, const struct ax_fixup *end, uint64_t rip)
{
	for (const struct ax_fixup *e = start; e < end; e++)
		if (e->rip == rip)
			return e->fixup;
	return 0;
}

extern const struct ax_fixup __start_ax_fixup[] __attribute__((weak));
extern const struct ax_fixup __stop_ax_fixup[] __attribute__((weak));

uint64_t ax_fixup_lookup(uint64_t rip)
{
	if (!__start_ax_fixup)
		return 0;
	return ax_fixup_lookup_in(__start_ax_fixup, __stop_ax_fixup, rip);
}
