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

/* If CONFIG_CONSOLE_SELFTEST: run ax_console_suite_run() (AXV-TEST markers).
 * If CONFIG_CONSOLE_SHELL: run the debug shell on the line discipline.
 * Otherwise (or if the shell returns): poll console input forever. Never returns. */
void ax_console_start(void) __attribute__((noreturn));

#endif
