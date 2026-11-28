/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/alloc.h - kernel memory hooks. STUB CONTRACT: declarations only.
 * Host tests implement these in tests/; L06 binds the real kernel heap later.
 * Nothing under kernel/fs may call libc malloc/free or kernel internals directly. */
#ifndef AX_ALLOC_H
#define AX_ALLOC_H
#include <stddef.h>
void *ax_alloc(size_t n);   /* zeroed memory, or NULL on failure */
void  ax_free(void *p);     /* NULL-safe */
#endif
