/* SPDX-License-Identifier: MIT */
#include <ax/syscall.h>
_Static_assert(AX_SYS_read == 0 && AX_SYS_write == 1 && AX_SYS_exit_group == 231, "syscall numbers");
_Static_assert(AX_ENOSYS == 38 && AX_EFAULT == 14 && AX_EINVAL == 22, "errno values");
_Static_assert(AX_SYS_NATIVE_BASE > AX_SYS_LINUX_LAST, "ranges overlap");
_Static_assert(AX_PATH_MAX == 4096 && AX_NAME_MAX == 255, "limits");
int main(void) { return 0; }
