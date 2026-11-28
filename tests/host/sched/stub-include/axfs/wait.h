/* SPDX-License-Identifier: GPL-3.0-only */
/* TEST-ONLY fallback copy of L07's axfs/wait.h declarations (kernel/fs/include/axfs/wait.h, owner L07-W04).
 * Searched AFTER kernel/fs/include, so the real header wins as soon as it is in the tree. Declarations only. */
#ifndef AXFS_WAIT_H
#define AXFS_WAIT_H
#include <stdint.h>
int  ax_wait_until(void *chan, int (*cond)(void *arg), void *arg);
int  ax_wait_until_ms(void *chan, int (*cond)(void *arg), void *arg, uint64_t ms);
void ax_wake(void *chan);
#endif
