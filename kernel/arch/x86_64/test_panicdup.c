/* SPDX-License-Identifier: GPL-3.0-only */
/* QEMU test trigger for tests/qemu/panicdup.sh (T034 follow-up, L04-W02). Build with CFLAGS=-DAX_PANICDUP_TEST
 * LDFLAGS=--wrap=bootcheck_finish: after the default boot (console_bringup has attached the serial and framebuffer sinks)
 * a #UD is raised in ring 0, and the exception dump is what the test inspects. Test scaffolding only. */
#ifdef AX_PANICDUP_TEST
void __wrap_bootcheck_finish(void)
{
	__asm__ volatile("ud2");
}
#endif
