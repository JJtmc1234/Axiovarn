/* SPDX-License-Identifier: MIT */
/* Other headers (e.g. axfs/vfs.h) repeat AX_E*, AX_NAME_MAX and AX_PATH_MAX as plain #defines with
 * identical values. That must compile in either include order. This SIMULATES that with copies of
 * the values; the real axfs/vfs.h lives on another branch (see docs/SYSCALL-ABI.md). */
#ifdef ORDER_OTHER_FIRST
#define AX_EPERM 1
#define AX_ENOENT 2
#define AX_EINVAL 22
#define AX_ENOSYS 38
#define AX_NAME_MAX   255
#define AX_PATH_MAX  4096
#endif
#include <ax/syscall.h>
#include <ax/abi_types.h>
#ifndef ORDER_OTHER_FIRST
#define AX_EPERM       1
#define AX_ENOENT      2
#define AX_EINVAL     22
#define AX_ENOSYS     38
#define AX_NAME_MAX   255
#define AX_PATH_MAX  4096
#endif
_Static_assert(AX_EPERM == 1 && AX_ENOSYS == 38 && AX_PATH_MAX == 4096, "values");
int main(void) { return 0; }
