/* SPDX-License-Identifier: MIT */
#include "perm_vfs.h"
#include <ax/abi_types.h>
int abi_order_c(void) { return AX_S_ISGID != 0; }
