/* SPDX-License-Identifier: GPL-3.0-only */
/* User memory access: range check here, fault-safe copy via the arch primitive. */
#include <ax/syscall_dispatch.h>
#include <ax/paging.h>

_Static_assert(AX_USER_RANGE_MIN == AX_USER_MIN && AX_USER_RANGE_MAX == AX_USER_MAX, "user range constants must match paging.h");

extern const ax_syscall_ops_t *ax_ops;
#define PAGE_SZ 4096ULL

int ax_copy_from_user(void *dst, uint64_t usrc, size_t len)
{
    if (!ax_user_range_ok(usrc, len))
        return -AX_EFAULT;
    if (len == 0)
        return 0;
    if (!ax_ops || !ax_ops->arch_copy_from_user)
        return -AX_EFAULT;
    return ax_ops->arch_copy_from_user(dst, usrc, len);
}

int ax_copy_to_user(uint64_t udst, const void *src, size_t len)
{
    if (!ax_user_range_ok(udst, len))
        return -AX_EFAULT;
    if (len == 0)
        return 0;
    if (!ax_ops || !ax_ops->arch_copy_to_user)
        return -AX_EFAULT;
    return ax_ops->arch_copy_to_user(udst, src, len);
}

/* Copies page-bounded chunks so bytes past the NUL (possibly on an unmapped
 * page) are never touched. Returns strlen, -EFAULT or -ENAMETOOLONG. */
int64_t ax_strncpy_from_user(char *dst, uint64_t usrc, size_t max)
{
    size_t n = 0;
    if (max == 0)
        return -AX_ENAMETOOLONG;
    while (n < max) {
        uint64_t addr = usrc + n;
        size_t chunk = (size_t)(PAGE_SZ - (addr % PAGE_SZ));
        if (chunk > max - n)
            chunk = max - n;
        int r = ax_copy_from_user(dst + n, addr, chunk);
        if (r < 0)
            return r;
        for (size_t i = 0; i < chunk; i++)
            if (dst[n + i] == '\0')
                return (int64_t)(n + i);
        n += chunk;
    }
    return -AX_ENAMETOOLONG;
}
