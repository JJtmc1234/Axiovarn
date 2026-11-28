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

const ax_syscall_ops_t ax_syscall_ops_boot = {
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
