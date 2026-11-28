/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/user_range.h - the ONE user-pointer range predicate (L04-W08, T005/T008).
 *
 * Valid user mappings are [AX_USER_RANGE_MIN, AX_USER_RANGE_MAX) (same values as AX_USER_MIN and
 * AX_USER_MAX in <ax/paging.h>; checked by a _Static_assert in kernel/syscall/usercopy.c).
 * AX_USER_RANGE_MIN works like Linux mmap_min_addr: nothing below 0x10000 can ever be mapped, so
 * rejecting it is exact. AX_USER_RANGE_MAX is exclusive; the page at it stays unmapped.
 *
 * len > 0 : true iff p >= MIN, p + len <= MAX, no wraparound.
 * len == 0: true for any p <= AX_USER_RANGE_TOP (read(fd, NULL, 0) is legal; nothing is touched).
 * Range check only: page presence is the job of the fixup-protected copy. */
#ifndef AX_USER_RANGE_H
#define AX_USER_RANGE_H
#include <stdint.h>

#define AX_USER_RANGE_MIN 0x0000000000010000ULL
#define AX_USER_RANGE_MAX 0x00007FFFFFFFF000ULL
#define AX_USER_RANGE_TOP 0x0000800000000000ULL   /* len == 0 only: end of the lower canonical half */

static inline int ax_user_range_valid(uint64_t p, uint64_t len)
{
	if (len == 0)
		return p <= AX_USER_RANGE_TOP;
	return p >= AX_USER_RANGE_MIN && p < AX_USER_RANGE_MAX &&
	       len <= AX_USER_RANGE_MAX - p;
}
#endif
