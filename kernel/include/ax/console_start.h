/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/console_start.h - console bring-up phase 2 (L03-W11 with W03/W12).
 * ax_console_boot_init() (W03, console_boot.c) sets up sinks; kmain then calls
 * ax_console_start(), which does not return. */
#ifndef AX_CONSOLE_START_H
#define AX_CONSOLE_START_H

struct ax_i8042_io;
/* i8042 port I/O used for the keyboard (CONFIG_CONSOLE_FB). Default: real x86 ports.
 * Host tests may point it at a fake before calling ax_console_start(). */
extern const struct ax_i8042_io *ax_console_start_kbd_io;

/* Pull pending input from the polled producers into the console input rings: serial RX
 * (ax_serial_console_rx_service), the PS/2 keyboard (ax_kbd_poll, which does nothing if a
 * keyboard IRQ owns the controller) and ax_console_poll(). Non-blocking, bounded, no
 * allocation; call it from an idle loop or a kernel thread. Safe to call before or after
 * ax_console_start() (the first call sets up the keyboard controller). It is the producer
 * side only: it never reads the rings. Each source has a single producer, so exactly one
 * polling context may run at a time: do NOT call it concurrently with ax_console_start()'s
 * own loop (use it instead of ax_console_start() when that must not take over the CPU).
 * If the serial RX interrupt is enabled, the serial part must be dropped by the owner. */
void ax_console_poll_input(void);

/* If CONFIG_CONSOLE_SELFTEST: run ax_console_suite_run() (AXV-TEST markers).
 * If CONFIG_CONSOLE_SHELL: run the debug shell on the line discipline.
 * Otherwise (or if the shell returns): poll console input forever. Never returns. */
void ax_console_start(void) __attribute__((noreturn));

#endif
