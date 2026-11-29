/* SPDX-License-Identifier: GPL-3.0-only */
/* Axiovarn VFS permission checks. Freestanding C: needs only stdint.h/stddef.h.
 * Policy: classic Unix mode bits, uid/gid, supplementary groups, plus a root
 * override. Per docs/PHILOSOPHY.md administrative access is never artificially
 * restricted: uid 0 (or a cred holding AX_CAP_DAC_OVERRIDE) passes every check except
 * "execute on a file with no execute bit at all", which stays the Unix rule. */
#ifndef AXFS_PERM_H
#define AXFS_PERM_H
#include <stddef.h>
#include <stdint.h>
#include <ax/syscall.h>
#include <ax/abi_types.h>


/* Mode bits (AX_S_IF*, AX_S_ISUID/GID/VTX, ...) and errnos (AX_EACCES, AX_EPERM, AX_EINVAL) come
 * from L05's ABI headers, the same ones the VFS uses. */
#ifndef AX_S_PERMMASK
#define AX_S_PERMMASK 07777u
#endif

/* requested access, may be OR-ed */
#define AX_MAY_EXEC  1u
#define AX_MAY_WRITE 2u
#define AX_MAY_READ  4u

#define AX_CRED_MAX_GROUPS 32

/* Capability bits (effective set). Only the filesystem-relevant ones are enforced here;
 * SETUID/SETGID/SYS_ADMIN are placeholders owned by the process layer (L05). uid 0 holds
 * every capability: ax_cred_init_root() sets AX_CAP_ALL, and ax_cred_has_cap() also
 * answers yes for uid 0 whatever the set says, so root is never restricted by policy. */
#define AX_CAP_DAC_OVERRIDE (1u << 0) /* bypass read/write/search mode checks */
#define AX_CAP_CHOWN        (1u << 1) /* change owner/group arbitrarily */
#define AX_CAP_FOWNER       (1u << 2) /* bypass owner-only checks (chmod, sticky, utimes) */
#define AX_CAP_SETUID       (1u << 3) /* placeholder */
#define AX_CAP_SETGID       (1u << 4) /* placeholder */
#define AX_CAP_SYS_ADMIN    (1u << 5) /* placeholder */
#define AX_CAP_ALL          0x3fu

/* Credentials. Plain fixed-size struct with no pointers and no VFS dependency, so the
 * process layer can embed or copy it. Supplementary groups: at most AX_CRED_MAX_GROUPS (32);
 * ngroups above that is clamped when checked, never read past the array. */
typedef struct ax_cred {
    uint32_t uid, gid;           /* effective ids used for checks */
    uint32_t ngroups;            /* supplementary group count, <= AX_CRED_MAX_GROUPS */
    uint32_t groups[AX_CRED_MAX_GROUPS];
    uint32_t caps;               /* effective AX_CAP_* set */
} ax_cred;

void ax_cred_init_root(ax_cred *c);                          /* uid 0, gid 0, AX_CAP_ALL */
void ax_cred_init_user(ax_cred *c, uint32_t uid, uint32_t gid); /* no groups, no caps */
/* Add a supplementary group. 0 on success, -AX_EINVAL if the list is full. */
int  ax_cred_add_group(ax_cred *c, uint32_t gid);

/* The attributes perm needs from an inode. */
typedef struct ax_perm_attr {
    uint32_t mode;               /* type + permission bits */
    uint32_t uid, gid;
} ax_perm_attr;

int  ax_cred_in_group(const ax_cred *c, uint32_t gid);
int  ax_cred_has_cap(const ax_cred *c, uint32_t cap);

/* 0 if allowed, -AX_EACCES if not, -AX_EINVAL on bad args. */
int  ax_perm_check(const ax_cred *c, const ax_perm_attr *a, uint32_t want);

/* Directory operations. dir must be a directory (else -EINVAL). */
int  ax_perm_may_lookup(const ax_cred *c, const ax_perm_attr *dir);   /* search (x) */
int  ax_perm_may_create(const ax_cred *c, const ax_perm_attr *dir);   /* w+x */
/* unlink/rename-away: w+x on dir, plus sticky-bit rule. */
int  ax_perm_may_delete(const ax_cred *c, const ax_perm_attr *dir, const ax_perm_attr *victim);

/* Owner-only operations. */
int  ax_perm_may_chmod(const ax_cred *c, const ax_perm_attr *a);
/* new_uid/new_gid of (uint32_t)-1 mean "unchanged". */
int  ax_perm_may_chown(const ax_cred *c, const ax_perm_attr *a, uint32_t new_uid, uint32_t new_gid);

/* Mode a new object gets: (req & ~(umask & 0777)), only type + 07777 kept; setgid dir inheritance is handled by
 * ax_perm_new_attr. ax_perm_create/ax_perm_mkdir take the mode before the umask and sanitise it
 * (see perm_vfs.c create_common: type bits above 07777 ignored, mkdir drops setuid/setgid). */
uint32_t ax_perm_apply_umask(uint32_t req_mode, uint32_t umask);
void ax_perm_new_attr(const ax_cred *c, const ax_perm_attr *parent, uint32_t req_mode,
                      uint32_t umask, ax_perm_attr *out);

/* Mode after chmod by cred: non-privileged callers not in the file's group lose setgid. */
uint32_t ax_perm_chmod_result(const ax_cred *c, const ax_perm_attr *a, uint32_t new_mode);
/* Mode after a write or chown by a non-privileged caller: clears suid/sgid. */
uint32_t ax_perm_clear_priv_on_write(const ax_cred *c, const ax_perm_attr *a);

#endif
