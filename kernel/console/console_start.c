/* SPDX-License-Identifier: GPL-3.0-only */
/* Console bring-up phase 2 (L03-W11).  Always built; features gated by CONFIG_*.
 * Host tested only: compile-checked, never run in a booted kernel. */
#include <ax/console.h>
#include <ax/console_start.h>
#ifdef CONFIG_CONSOLE_SERIAL
#include "serial_console.h" /* W02: ax_serial_console_rx_service() */
#endif
#ifdef CONFIG_CONSOLE_FB
#include <ax/kbd.h> /* W08: PS/2 keyboard, polled */
#endif
#ifdef CONFIG_CONSOLE_SELFTEST
#include <ax/console_selftest.h>
#endif
#ifdef CONFIG_CONSOLE_SHELL
#include <ax/ldisc.h>
#include <ax/shell.h>
#endif

static inline void cpu_relax(void)
{
#if defined(__x86_64__) || defined(__i386__)
	__asm__ volatile("pause" ::: "memory");
#endif
}

#ifdef CONFIG_CONSOLE_FB
/* Test seam: host tests replace this with a fake controller. Default is real port I/O. */
const struct ax_i8042_io *ax_console_start_kbd_io = &ax_i8042_x86_io;
static struct ax_i8042 kbd;
static int kbd_ok, kbd_tried;

/* One-time controller setup, done by whichever of ax_console_start() or
 * ax_console_poll_input() runs first. kbd_ok stays 0 if there is no controller. */
static void kbd_setup(void)
{
	if (kbd_tried)
		return;
	kbd_tried = 1;
	kbd_ok = ax_i8042_init(&kbd, ax_console_start_kbd_io, &ax_keymap_us);
}
#endif

/* Pull pending input from every polled source into the console input rings.
 * Polling is the default; nothing here enables an IRQ. Each source has exactly
 * one producer (inring.h): serial RX only via ax_serial_console_rx_service()
 * (W02's sink has no read_byte on purpose), keyboard only via ax_kbd_poll(),
 * which returns 0 by itself if a keyboard IRQ owns the controller. */
void ax_console_poll_input(void)
{
#ifdef CONFIG_CONSOLE_FB
	kbd_setup();
#endif
#ifdef CONFIG_CONSOLE_SERIAL
	ax_serial_console_rx_service();
#endif
#ifdef CONFIG_CONSOLE_FB
	if (kbd_ok)
		ax_kbd_poll(&kbd);
#endif
	ax_console_poll(); /* sinks that expose read_byte, if any */
}

#ifdef CONFIG_CONSOLE_SHELL
/* Byte source for the shell. Producers keep running while we wait. If another consumer
 * (the tty layer) claims console input, stop reading and return -1 so the shell ends:
 * the single-consumer rule says only the claimer may read the rings. */
static int shell_getbyte(void *ctx)
{
	uint8_t c;

	(void)ctx;
	for (;;) {
		if (ax_console_input_claimed())
			return -1;
		if (ax_console_read(&c, 1, AX_CREAD_NONBLOCK) > 0)
			return c;
		ax_console_poll_input();
		cpu_relax();
	}
}
#endif

void ax_console_start(void)
{
#ifdef CONFIG_CONSOLE_FB
	kbd_setup(); /* kbd_ok false: no controller, skip keyboard */
#endif
#ifdef CONFIG_CONSOLE_SELFTEST
	ax_console_suite_run();
#endif
#ifdef CONFIG_CONSOLE_SHELL
	{
		static struct ax_ldisc ld;
		static struct ax_shell sh;
		static struct ax_shell_env env;
		static struct ax_shell_ldisc src;

		ax_shell_console_env(&env);
		ax_shell_init(&sh, &env);
		ax_ldisc_init(&ld, ax_shell_console_echo, 0);
		ax_shell_ldisc_init(&src, &ld, shell_getbyte, 0);
		/* ax_shell_run() returns on Ctrl-D (EOF) or when console input gets claimed. While
		 * claimed we only run the producers; once released the shell starts again. There is
		 * no userspace to fall back to, so EOF restarts the shell instead of going silent. */
		for (;;) {
			ax_shell_run(&sh, &src.io);
			if (ax_console_input_claimed()) {
				while (ax_console_input_claimed()) {
					ax_console_poll_input();
					cpu_relax();
				}
				continue;
			}
			ax_console_puts("\r\nconsole: shell exited (EOF), restarting\r\n");
		}
	}
#endif
	/* No shell (or it stopped): keep draining input. No hlt: without a timer or
	 * RX interrupt wired up, hlt would never wake. */
	for (;;) {
		ax_console_poll_input();
		cpu_relax();
	}
}
