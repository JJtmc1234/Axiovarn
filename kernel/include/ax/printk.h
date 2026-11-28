/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef AX_PRINTK_H
#define AX_PRINTK_H

#ifndef __ASSEMBLY__
#include <stdarg.h>
#include <ax/types.h>

/* Raw formatted output to the console sink (serial by default).
 * Supported: %s %d %u %x %p %c %%.
 * Flags: 0 (zero pad) and - (left align). Width: decimal digits, e.g. %04x %08lx %016llx %5d.
 * Length for d u x: l, ll, z (size_t). %p always prints 0x + 16 hex digits.
 * Width is clamped to 64 columns (MAX_WIDTH); %c and %p ignore width and flags.
 * An unknown conversion is printed literally and consumes no argument. */
void printk(const char *fmt, ...) AX_PRINTF(1, 2);
void ax_vprintk(const char *fmt, va_list ap);

typedef void (*ax_log_sink_t)(char c);
void ax_log_set_sink(ax_log_sink_t sink);
/* Currently installed sink; the default serial sink counts. Lets sinks chain (klog, console). */
ax_log_sink_t ax_log_get_sink(void);

#endif /* !__ASSEMBLY__ */

#endif
