/* SPDX-License-Identifier: MIT */
/* Host stub of the allocator interface kernel/proc uses: both the current names (ax_alloc/ax_free, zeroed) and the
 * older ax_kzalloc/ax_kfree. Implemented by the tests. */
#ifndef AX_ALLOC_H
#define AX_ALLOC_H
#include <stddef.h>
void *ax_alloc(size_t size);   /* zeroed, NULL on failure */
void  ax_free(void *p);        /* NULL-safe */
void *ax_kzalloc(size_t size);
void  ax_kfree(void *p);
#endif
