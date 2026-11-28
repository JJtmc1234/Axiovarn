/* SPDX-License-Identifier: MIT */
/* Host-side allocator for tests: zeroed, counted, with failure injection. */
#include <stdlib.h>
#include <string.h>
#include "host_alloc.h"

long host_outstanding;
long host_fail_after = -1; /* fail the allocation after this many successes; -1 = never */

void (*host_alloc_hook)(void);

void *ax_alloc(size_t n)
{
    if (host_alloc_hook) host_alloc_hook();
    if (host_fail_after == 0) return NULL;
    if (host_fail_after > 0) host_fail_after--;
    void *p = calloc(1, n ? n : 1);
    if (p) host_outstanding++;
    return p;
}

void ax_free(void *p)
{
    if (!p) return;
    host_outstanding--;
    free(p);
}

uint64_t host_now = 1000;
uint64_t ax_time_now(void) { return host_now; }
