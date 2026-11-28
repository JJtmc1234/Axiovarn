/* SPDX-License-Identifier: MIT */
/* TEST-ONLY fallback copy of L06's ax/alloc.h contract (declarations identical).
 * Searched after kernel/include, so the real header wins once it is on this branch. */
#ifndef AX_ALLOC_H
#define AX_ALLOC_H
#include <stddef.h>
void *ax_alloc(size_t n);   /* zeroed memory, or NULL on failure */
void  ax_free(void *p);     /* NULL-safe */
#endif
