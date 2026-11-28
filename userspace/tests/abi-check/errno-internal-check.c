/* SPDX-License-Identifier: MIT */
/* Kernel-internal restart codes: compile check, freestanding. */
#include <ax/syscall.h>
#include <ax/errno_internal.h>
_Static_assert(AX_ERESTARTSYS == 512 && AX_ERESTARTNOINTR == 513 && AX_ERESTARTNOHAND == 514 &&
               AX_ERESTART_RESTARTBLOCK == 516, "restart code values");
_Static_assert(AX_ERESTARTSYS > AX_EFTYPE && AX_ERESTART_RESTARTBLOCK <= AX_MAX_ERRNO, "restart range");
_Static_assert(AX_ERESTART == 85, "user errno ERESTART unchanged");
_Static_assert(AX_IS_ERESTART(-512L) && AX_IS_ERESTART(-516L) && !AX_IS_ERESTART(-4L) && !AX_IS_ERESTART(-515L) &&
               !AX_IS_ERESTART(-85L) && !AX_IS_ERESTART(-517L), "AX_IS_ERESTART");
int main(void) { return 0; }
