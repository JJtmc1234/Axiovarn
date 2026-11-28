/* SPDX-License-Identifier: GPL-3.0-only */
/* Console log glue: hooks printk/ax_log output to the console fan-out.
 * Separate from console.c so units that link only the console core do not
 * need ax_log_set_sink. L03-W01 */
#include <ax/console.h>
#include <ax/printk.h>

static ax_log_sink_t chained_prev;   /* NULL: no previous custom sink */

static void log_char_sink(char c)
{
    if (chained_prev) {
        chained_prev(c);                    /* writes serial itself */
        ax_console_write_nonserial(&c, 1);  /* everything but serial */
    } else {
        ax_console_write(&c, 1);
    }
}

void ax_console_log_attach_with_prev(ax_log_sink_t prev)
{
    if (prev == log_char_sink) return;      /* already attached */
    chained_prev = prev;
    ax_log_set_sink(log_char_sink);
}

/* ax_log_get_sink() comes from printk.c (L14/L06).  Declared weak so this
 * file links whether or not the getter exists: if absent the address is NULL
 * and we behave as with no previous sink.  Compatible with the real prototype
 * in ax/printk.h when it is present. */
extern ax_log_sink_t ax_log_get_sink(void) __attribute__((weak));

void ax_console_log_attach(void)
{
    ax_console_log_attach_with_prev(ax_log_get_sink ? ax_log_get_sink() : NULL);
}
