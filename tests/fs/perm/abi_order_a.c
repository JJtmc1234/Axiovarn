/* SPDX-License-Identifier: MIT */
/* compile-only: abi_types.h before and after perm.h / perm_vfs.h (which pulls vfs.h) must not clash */
#include <ax/abi_types.h>
#include "perm.h"
#include <ax/abi_types.h>
#include <ax/syscall.h>
int abi_order_a(void) { return AX_S_ISUID != 0 && AX_S_PERMMASK != 0; }
