/* SPDX-License-Identifier: MIT */
/* Host stub for the L07 vfs calls kernel/proc makes (ax_fdtable_*, ax_fd_*, ax_dentry_*), written for T008 tests.
 * Shapes come from W11's stub header kernel/proc/tests/include/axfs/vfs.h. Simple, refcount-free dentries;
 * file objects are not used by the procinfo suite, so tables stay empty. Counts live tables for leak checks. */
#include <stdlib.h>
#include <axfs/vfs.h>
#include <ax/syscall.h>
int stub_tables_live;
ax_fdtable *ax_fdtable_new(void) { stub_tables_live++; return calloc(1, sizeof(ax_fdtable)); }
void ax_fdtable_free(ax_fdtable *t) { if (t) { stub_tables_live--; free(t); } }
ax_fdtable *ax_fdtable_clone(const ax_fdtable *o) { (void)o; return ax_fdtable_new(); }
int ax_fd_close(ax_fdtable *t, int fd) { (void)t; (void)fd; return -AX_EBADF; }
int ax_fd_dup(ax_fdtable *t, int fd) { (void)t; (void)fd; return -AX_EBADF; }
int ax_fd_dup2(ax_fdtable *t, int fd, int nfd) { (void)t; (void)fd; (void)nfd; return -AX_EBADF; }
void ax_fd_close_on_exec(ax_fdtable *t) { (void)t; }
int ax_fd_set_cloexec(ax_fdtable *t, int fd, int on) { (void)t; (void)fd; (void)on; return -AX_EBADF; }
ax_file *ax_fd_get(ax_fdtable *t, int fd) { (void)t; (void)fd; return NULL; }
ax_dentry *ax_dentry_get(ax_dentry *d) { return d; }
void ax_dentry_put(ax_dentry *d) { (void)d; }
