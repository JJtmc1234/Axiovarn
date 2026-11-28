#ifndef AX_LOG_H
#define AX_LOG_H

#include <ax/types.h>

/* Kernel log hook. printk() output goes through this. L07 stubs against it. */

void printk(const char *fmt, ...) AX_PRINTF(1, 2);

/* Supported: %s %d %u %x %p %c %% */

/* Optional sink: called with every formatted character. Default sink is serial. */
typedef void (*ax_log_sink_t)(char c);
void ax_log_set_sink(ax_log_sink_t sink);

void panic(const char *fmt, ...) AX_NORETURN AX_PRINTF(1, 2);

#endif
