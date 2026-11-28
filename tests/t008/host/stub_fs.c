/* SPDX-License-Identifier: MIT */
/* Host stub for the L07 vfs calls kernel/proc makes (ax_fdtable_*, ax_fd_*, ax_dentry_*), written for T008 tests.
 * Shapes come from W11's stub header kernel/proc/tests/include/axfs/vfs.h. Simple, refcount-free dentries;
 * file objects are not used by the procinfo suite, so tables stay empty. Counts live tables for leak checks. */
#include <stdlib.h>
#include <axfs/vfs.h>
#include <axfs/perm.h>
#include <ax/syscall.h>
int stub_tables_live;
#define WEAK __attribute__((weak))
WEAK ax_fdtable *ax_fdtable_new(void) { stub_tables_live++; return calloc(1, sizeof(ax_fdtable)); }
WEAK void ax_fdtable_free(ax_fdtable *t) { if (t) { stub_tables_live--; free(t); } }
WEAK ax_fdtable *ax_fdtable_clone(const ax_fdtable *o) { (void)o; return ax_fdtable_new(); }
WEAK int ax_fd_close(ax_fdtable *t, int fd) { (void)t; (void)fd; return -AX_EBADF; }
WEAK int ax_fd_dup(ax_fdtable *t, int fd) { (void)t; (void)fd; return -AX_EBADF; }
WEAK int ax_fd_dup2(ax_fdtable *t, int fd, int nfd) { (void)t; (void)fd; (void)nfd; return -AX_EBADF; }
WEAK void ax_fd_close_on_exec(ax_fdtable *t) { (void)t; }
WEAK int ax_fd_set_cloexec(ax_fdtable *t, int fd, int on) { (void)t; (void)fd; (void)on; return -AX_EBADF; }
WEAK ax_file *ax_fd_get(ax_fdtable *t, int fd) { (void)t; (void)fd; return NULL; }
WEAK ax_dentry *ax_dentry_get(ax_dentry *d) { return d; }
WEAK void ax_dentry_put(ax_dentry *d) { (void)d; }

/* Fakes for the process-layer hooks added in later W11 tips (T008 tests own these; behaviour is the minimum the
 * procinfo suite needs: the suite never inspects fd flags or credentials beyond uid 0). All weak so a tree whose
 * own test support provides the real fakes wins at link time. */
WEAK void ax_fdtable_set_owner(ax_fdtable *t, uint64_t owner) { (void)t; (void)owner; }
WEAK int ax_fd_get_cloexec(const ax_fdtable *t, int fd) { (void)t; (void)fd; return 0; }
WEAK int ax_fd_get_flags(const ax_fdtable *t, int fd) { (void)t; (void)fd; return 0; }
WEAK int ax_fd_set_flags(ax_fdtable *t, int fd, uint32_t flags) { (void)t; (void)fd; (void)flags; return -AX_EBADF; }
WEAK void ax_cred_init_root(ax_cred *c) { for (unsigned i = 0; i < sizeof *c; i++) ((char *)c)[i] = 0; c->caps = ~0u; /* all capabilities (AX_CAP_ALL is not defined by every tip's perm.h) */ }
WEAK int ax_cred_has_cap(const ax_cred *c, uint32_t cap) { return c->uid == 0 || (c->caps & cap) == cap; }

/* proc.c exit path (signals branch): the real hook closes every fd; the procinfo suite never holds fds. */
WEAK void ax_fd_exit(ax_fdtable *t) { (void)t; }
