/* SPDX-License-Identifier: MIT */
/* Host stubs for kernel services virtqueue.c uses (ax/alloc.h). HOST-TESTED infrastructure. */
#include <stdlib.h>
#include <stddef.h>
void *ax_alloc(size_t n) { return calloc(1, n); }   /* kernel ax_alloc returns zeroed memory */
void ax_free(void *p) { free(p); }
