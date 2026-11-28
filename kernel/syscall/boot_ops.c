/* SPDX-License-Identifier: MIT */
/* Boot ops table for the syscall dispatcher (L05-W10). Only backends that EXIST IN MAIN are wired; see docs/BOOT-OPS.md
 * for every slot (present or absent, owner). Absent slots stay NULL on purpose: the dispatcher returns -ENOSYS rather
 * than a fake result.
 *
 * ax_syscall_boot_init() needs no heap and no pmm: it only calls ax_syscall_init() on a static const table. */
#include <ax/syscall_boot.h>
#include <ax/arch_user.h>
#include <ax/random.h>

#if defined(AX_NEG_BOOT_NO_RANDOM) && !defined(AX_TEST_BUILD)
#error "AX_NEG_BOOT_NO_RANDOM is a test-build mutation (negative control) and needs -DAX_TEST_BUILD"
#endif

const ax_syscall_ops_t ax_syscall_ops_boot = {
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
	ax_syscall_init(&ax_syscall_ops_boot);
	return n;
}
