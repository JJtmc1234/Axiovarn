/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef AXFS_VFS_INTERNAL_H
#define AXFS_VFS_INTERNAL_H
#include <axfs/vfs.h>
size_t ax_strlen_(const char *s);
int    ax_streq_(const char *a, const char *b);
void   ax_memcpy_(void *d, const void *s, size_t n);
int    ax_streq_nocase_(const char *a, const char *b);
int    ax_opt_has_(const char *opts, const char *key);   /* exact comma separated key match */
int    ax_name_ok_(const char *name);     /* 0 ok, else -AX_E* */
int    ax_sb_rdonly_(const ax_super *sb);
void   ax_dentry_prune_(ax_dentry *d);  /* drop cache-only descendants of d */
#endif
