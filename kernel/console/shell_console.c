/* SPDX-License-Identifier: GPL-3.0-only */
/* Binds the debug shell to the console core (ax/console.h). Kernel build only. */
#include <ax/shell.h>
#include <ax/console.h>

void ax_shell_console_echo(void *ctx, const char *s, size_t n)
{
	(void)ctx;
	ax_console_write(s, n);
}

void (*ax_shell_idle)(void);

void ax_shell_console_env(struct ax_shell_env *env)
{
	env->write = ax_shell_console_echo;
	env->clear = 0;        /* ANSI fallback; needs vt parser in front of fb term (W05/W06) */
	env->uptime_ms = 0;    /* until T006 timer exists */
	env->ctx = 0;
}

/* Polls sinks until a byte arrives (IRQ RX not available yet). */
int ax_shell_console_getbyte(void *ctx)
{
	uint8_t c;
	(void)ctx;
	for (;;) {
		long r = ax_console_read(&c, 1, AX_CREAD_NONBLOCK);
		if (r > 0)
			return c;
		ax_console_poll();
		if (ax_shell_idle)
			ax_shell_idle();
	}
}
