#ifndef AX_PRINTK_H
#define AX_PRINTK_H

#include <stdarg.h>
#include <ax/types.h>

/* Raw formatted output to the console sink (serial by default).
 * Supported: %s %d %u %x %p %c %% with optional l or ll for d u x. */
void printk(const char *fmt, ...) AX_PRINTF(1, 2);
void ax_vprintk(const char *fmt, va_list ap);

typedef void (*ax_log_sink_t)(char c);
void ax_log_set_sink(ax_log_sink_t sink);

#endif
