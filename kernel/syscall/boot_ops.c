/* SPDX-License-Identifier: GPL-3.0-only */
/* Boot ops table for the syscall dispatcher (L05-W10). Only backends that EXIST IN MAIN are wired; see docs/BOOT-OPS.md
 * for every slot (present or absent, owner). Absent slots stay NULL on purpose: the dispatcher returns -ENOSYS rather
 * than a fake result.
 *
 * ax_syscall_boot_init() needs no heap and no pmm: it only calls ax_syscall_init() on a static const table. */
#include <ax/syscall_boot.h>
#include <ax/arch_user.h>
#include <ax/random.h>
#include <ax/serial.h>

#if defined(AX_NEG_BOOT_NO_RANDOM) && !defined(AX_TEST_BUILD)
#error "AX_NEG_BOOT_NO_RANDOM is a test-build mutation (negative control) and needs -DAX_TEST_BUILD"
#endif

#ifndef AX_BOOT_NO_CONSOLE
/* INTERIM console for fd 1 and 2 (fds_bound == 0): a polled serial write. To be replaced by the T007 console (L03/L06);
 * -DAX_BOOT_NO_CONSOLE builds the table without it (the host test uses that to show the slot is optional). */
static int64_t boot_console_write(const void *buf, size_t n)
{
	const char *p = buf;
	for (size_t i = 0; i < n; i++)
		serial_putc(p[i]);
	return (int64_t)n;
}
#endif

#ifdef AX_TEST_BUILD
extern int64_t ax_test_shutdown(int how, int status);   /* ops_test_shutdown.c: ends the QEMU run via isa-debug-exit */
#endif

/* BOOT-ONLY exit (T043): there is no process table yet, so the one ring 3 init ends the machine run. Prints "init: exit N" on
 * serial (always, so a failing init is never a silent hang), then: test build -> ax_test_shutdown(POWER_OFF, code): code 0 ->
 * QEMU rc 33, nonzero -> rc 35; normal build -> "init exited N, halting" and a cli;hlt loop (panic-style, no reboot).
 * Does not return, as the ops contract says. -DAX_BOOT_EXIT_RETURNS (host test only) makes it return after the message so a
 * host test can call it; the freestanding kernel never defines it. W11's real exit (AX_PROC_ENABLE=1) replaces this slot. */
static void boot_put(const char *s) { while (*s) serial_putc(*s++); }
static void boot_exit(int code, int whole)
{
	char d[4]; int n = 0;
	(void)whole;
	code &= 0xFF;                                  /* the dispatcher already masks; Linux keeps the low 8 bits */
	if (code >= 100) d[n++] = (char)('0' + code / 100);
	if (code >= 10) d[n++] = (char)('0' + (code / 10) % 10);
	d[n++] = (char)('0' + code % 10); d[n] = 0;
	boot_put("init: exit "); boot_put(d); boot_put("\n");
#ifdef AX_TEST_BUILD
	(void)ax_test_shutdown(0 /* POWER_OFF */, code);
#else
	boot_put("PANIC: init exited "); boot_put(d); boot_put(", halting\n");
#endif
#ifndef AX_BOOT_EXIT_RETURNS
	for (;;) __asm__ volatile("cli; hlt");
#endif
}

const ax_syscall_ops_t ax_syscall_ops_boot = {
	.exit                = boot_exit,                /* BOOT-ONLY init exit, see above */
#ifndef AX_BOOT_NO_CONSOLE
	.console_write       = boot_console_write,       /* INTERIM polled serial, see above */
#endif
#ifdef AX_TEST_BUILD
	.shutdown            = ax_test_shutdown,         /* TEST BUILDS ONLY: a normal kernel has no shutdown slot */
#endif
	.arch_copy_from_user = ax_arch_copy_from_user,   /* W12, kernel/arch/x86_64/usercopy_arch.c, fault-safe */
	.arch_copy_to_user   = ax_arch_copy_to_user,
	.set_fs_base         = ax_arch_set_fs_base,      /* W12, same file */
	.get_fs_base         = ax_arch_get_fs_base,
#ifndef AX_NEG_BOOT_NO_RANDOM
	.random_fill         = ax_rng_getrandom,         /* L16 T020, kernel/core/random.c; the RNG is unseeded until random_boot_init() */
#endif
};

unsigned ax_syscall_boot_init(void)
{
	unsigned n = 0;
#define X(f) n += ax_syscall_ops_boot.f != 0;
	AX_BOOT_OPS_SLOTS(X)
#undef X
#ifdef AX_TEST_BUILD
	n += ax_syscall_ops_boot.shutdown != 0;   /* test builds count the test-only shutdown slot too */
#endif
	ax_syscall_init(&ax_syscall_ops_boot);
	return n;
}
