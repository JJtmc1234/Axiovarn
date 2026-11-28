/* SPDX-License-Identifier: MIT */
/* net_host_fd.c - fd-table helpers for the socket host tests (T033, S0). HOST-MODEL. Links against the real
 * the kernel/fs/vfs sources (ax_fdtable_*, ax_fd_*), so the tables behave like the kernel's. */
#include "net_host.h"
#include <axfs/vfs.h>

ax_fdtable *net_host_fdtable_new(uint64_t owner)
{
	ax_fdtable *t = ax_fdtable_new();
	if (t) ax_fdtable_set_owner(t, owner);
	return t;
}

/* Occupy the lowest free slots with placeholder open files (no dentry) until n slots are in use in total.
 * Returns the number of slots in use afterwards, or -1 on allocation failure. Placeholders are released by
 * ax_fd_close / ax_fdtable_free like any file (a NULL dentry is accepted by ax_dentry_put). */
int net_host_fdtable_fill(ax_fdtable *t, int n)
{
	int used = 0;
	for (int i = 0; i < AX_FD_MAX; i++) if (t->slot[i]) used++;
	for (int i = 0; i < AX_FD_MAX && used < n; i++) {
		if (t->slot[i]) continue;
		ax_file *f = ax_alloc(sizeof *f);
		if (!f) return -1;
		f->refcount = 1;
		t->slot[i] = f;
		used++;
	}
	return used;
}

int net_host_fdtable_used(const ax_fdtable *t)
{
	int used = 0;
	for (int i = 0; i < AX_FD_MAX; i++) if (t->slot[i]) used++;
	return used;
}
