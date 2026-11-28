/* SPDX-License-Identifier: GPL-3.0-only */
/* QEMU test trigger for tests/qemu/panicfmt.sh (L04-W02): after the default boot, ax_exception_panic is called with a format that
 * exercises %#x %s, %X, %o, widths, flags and an unknown spec. Build with -DAX_PANICFMT_TEST LDFLAGS=--wrap=bootcheck_finish. */
#ifdef AX_PANICFMT_TEST
#include <ax/cpu.h>
#include <ax/exception.h>

void __wrap_bootcheck_finish(void)
{
	static struct ax_regs r;
	r.vector = 6;
	ax_exception_panic(&r, "FMT %#x %s|%X|%o|%5d|%-4d|%05d|%q %s|%ld|%%|%c", 42u, "hi", 255u, 8u, 7, 7, 42, "yo", -5L, 'z');
}
#endif
