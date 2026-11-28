/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/sched_selftest.h - QEMU scheduler self-test (kernel/sched/sched_selftest.c). */
#ifndef AX_SCHED_SELFTEST_H
#define AX_SCHED_SELFTEST_H
int ax_sched_selftest(void);            /* runs the suite, returns 0 if all passed */
void ax_sched_selftest_main(void) __attribute__((noreturn));  /* run, then isa-debug-exit 0x10/0x11 */
#endif
