/* SPDX-License-Identifier: MIT */
#include <ax/abi_types.h>
#include "perm_vfs.h"
#include <ax/abi_types.h>
#include "perm.h"
int abi_order_b(void) { return AX_S_ISVTX != 0; }
