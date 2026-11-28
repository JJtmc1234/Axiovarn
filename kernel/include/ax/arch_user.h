/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/arch_user.h - arch primitives behind W10's ax_syscall_ops_t (T008, L05-W12). x86-64.
 * Signatures match ax_syscall_ops_t: arch_copy_from_user, arch_copy_to_user, set_fs_base, get_fs_base.
 * Copies survive a page fault on the user side (see <ax/fixup.h>) and return -14 (-EFAULT); no partial
 * count is reported. Ranges are re-checked here (below 0x0000800000000000, no wrap). */
#ifndef AX_ARCH_USER_H
#define AX_ARCH_USER_H
#include <stddef.h>
#include <stdint.h>
#include <ax/user_range.h>

int ax_arch_copy_from_user(void *kdst, uint64_t usrc, size_t n);
int ax_arch_copy_to_user(uint64_t udst, const void *ksrc, size_t n);

/* FS base for musl TLS (ARCH_SET_FS/ARCH_GET_FS). set returns 0 or -22 (-EINVAL) if base is not a user
 * address. The scheduler must save/restore the value per thread on context switch (W08/W11): the MSR
 * is not per-thread by itself. */
int      ax_arch_set_fs_base(uint64_t base);
uint64_t ax_arch_get_fs_base(void);

/* Pure helper, host testable: is [p, p+len) wholly in the user half? */
static inline int ax_arch_user_range_ok(uint64_t p, uint64_t len)
{
	return ax_user_range_valid(p, len);   /* shared predicate, <ax/user_range.h> */
}
#endif
