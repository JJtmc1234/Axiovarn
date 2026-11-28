/* SPDX-License-Identifier: MIT */
/* Compatibility shim. The Linux x86-64 constants and structs that tests used to get from here
 * (futex, fcntl, flock, clone, rlimit, wait macros, ax_tms, ...) now live in <ax/abi_types.h>
 * (L05, merge13), with the same AX_ names and values. Kept only so existing
 * `#include "axt_linux.h"` lines keep compiling; new code should include <ax/abi_types.h>.
 * Host values are checked by check-linux.sh (HOST-TOOL). Add a STOPGAP item here again, guarded with
 * #ifndef, only if a test needs something abi_types.h lacks. */
#ifndef AXT_LINUX_H
#define AXT_LINUX_H
#include <ax/abi_types.h>
#endif /* AXT_LINUX_H */
