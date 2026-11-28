/* SPDX-License-Identifier: MIT */
/* neg_values.c - NEGATIVE CONTROL for test_compat_host.c: one deliberately wrong comparison. build_and_run.sh compiles this
 * and it MUST FAIL with a static assertion; if it compiles, the value check is not checking anything. */
#define _GNU_SOURCE
#include <sys/socket.h>
#define AX_HOST_TEST 1
#include "ax_net_compat.h"
_Static_assert((long long)(AX_SO_PEERCRED + 1) == (long long)SO_PEERCRED, "AX_SO_PEERCRED + 1 differs from host SO_PEERCRED (deliberate)");
