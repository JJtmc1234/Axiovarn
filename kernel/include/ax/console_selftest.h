/* SPDX-License-Identifier: GPL-3.0-only */
/* In-kernel AXV-TEST "console" suite (L03-W11, T007). */
#ifndef AX_CONSOLE_SELFTEST_H
#define AX_CONSOLE_SELFTEST_H

/* Runs the suite and prints AXV-TEST markers through ax_console_write().
 * Returns the number of failed cases. Call after ax_console_init() and after
 * the real sinks are registered. It uses temporary capture sinks and removes
 * them before printing results. */
int ax_console_suite_run(void);

#endif
