/* SPDX-License-Identifier: MIT */
/* Host stub: kernel/proc only needs the opaque type. */
#ifndef AX_PAGING_H
#define AX_PAGING_H
struct ax_aspace;
/* Mirrors kernel/include/ax/paging.h (AX_USER_MIN line 121, AX_USER_MAX line 126). kernel/syscall/usercopy.c has a
 * _Static_assert tying them to AX_USER_RANGE_MIN/MAX (ax/user_range.h), so a stale value here breaks the build. */
#define AX_USER_MIN 0x0000000000010000ull
#define AX_USER_MAX 0x00007FFFFFFFF000ull
#endif
