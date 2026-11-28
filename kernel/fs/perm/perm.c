/* SPDX-License-Identifier: GPL-3.0-only */
#include "perm.h"

#define NOID ((uint32_t)-1)

void ax_cred_init_root(ax_cred *c)
{
    uint32_t i;
    c->uid = 0; c->gid = 0; c->ngroups = 0; c->caps = AX_CAP_ALL;
    for (i = 0; i < AX_CRED_MAX_GROUPS; i++) c->groups[i] = 0;
}

void ax_cred_init_user(ax_cred *c, uint32_t uid, uint32_t gid)
{
    ax_cred_init_root(c);
    c->uid = uid; c->gid = gid; c->caps = 0;
}

int ax_cred_add_group(ax_cred *c, uint32_t gid)
{
    if (c->ngroups >= AX_CRED_MAX_GROUPS) return -AX_EINVAL;
    c->groups[c->ngroups++] = gid;
    return 0;
}

int ax_cred_has_cap(const ax_cred *c, uint32_t cap)
{
    return c->uid == 0 || (c->caps & cap) == cap;
}

int ax_cred_in_group(const ax_cred *c, uint32_t gid)
{
    if (c->gid == gid) return 1;
    uint32_t n = c->ngroups > AX_CRED_MAX_GROUPS ? AX_CRED_MAX_GROUPS : c->ngroups;
    for (uint32_t i = 0; i < n; i++)
        if (c->groups[i] == gid) return 1;
    return 0;
}

static int is_dir(const ax_perm_attr *a) { return (a->mode & AX_S_IFMT) == AX_S_IFDIR; }

int ax_perm_check(const ax_cred *c, const ax_perm_attr *a, uint32_t want)
{
    if (!c || !a || (want & ~7u) || want == 0) return -AX_EINVAL;
    if (ax_cred_has_cap(c, AX_CAP_DAC_OVERRIDE)) {
        /* Admin override. Exec on a non-directory still needs some x bit, as on
         * every Unix, otherwise "run this data file" would be a silent footgun. */
        if ((want & AX_MAY_EXEC) && !is_dir(a) && !(a->mode & 0111u))
            return -AX_EACCES;
        return 0;
    }
    uint32_t bits;
    if (c->uid == a->uid)            bits = (a->mode >> 6) & 7u;
    else if (ax_cred_in_group(c, a->gid)) bits = (a->mode >> 3) & 7u;
    else                             bits = a->mode & 7u;
    return (bits & want) == want ? 0 : -AX_EACCES;
}

int ax_perm_may_lookup(const ax_cred *c, const ax_perm_attr *dir)
{
    if (!c || !dir || !is_dir(dir)) return -AX_EINVAL;
    return ax_perm_check(c, dir, AX_MAY_EXEC);
}

int ax_perm_may_create(const ax_cred *c, const ax_perm_attr *dir)
{
    if (!c || !dir || !is_dir(dir)) return -AX_EINVAL;
    return ax_perm_check(c, dir, AX_MAY_WRITE | AX_MAY_EXEC);
}

int ax_perm_may_delete(const ax_cred *c, const ax_perm_attr *dir, const ax_perm_attr *victim)
{
    if (!c || !dir || !victim || !is_dir(dir)) return -AX_EINVAL;
    int r = ax_perm_check(c, dir, AX_MAY_WRITE | AX_MAY_EXEC);
    if (r) return r;
    if ((dir->mode & AX_S_ISVTX) && !ax_cred_has_cap(c, AX_CAP_FOWNER) &&
        c->uid != victim->uid && c->uid != dir->uid)
        return -AX_EPERM;      /* sticky dir, owner of neither: EPERM (EACCES is for missing w+x) */
    return 0;
}

int ax_perm_may_chmod(const ax_cred *c, const ax_perm_attr *a)
{
    if (!c || !a) return -AX_EINVAL;
    if (c->uid == a->uid || ax_cred_has_cap(c, AX_CAP_FOWNER)) return 0;
    return -AX_EPERM;
}

int ax_perm_may_chown(const ax_cred *c, const ax_perm_attr *a, uint32_t new_uid, uint32_t new_gid)
{
    if (!c || !a) return -AX_EINVAL;
    if (ax_cred_has_cap(c, AX_CAP_CHOWN)) return 0;
    /* Unprivileged: owner may not give the file away, may only move it to a
     * group they belong to. */
    if (c->uid != a->uid) return -AX_EPERM;
    if (new_uid != NOID && new_uid != a->uid) return -AX_EPERM;
    if (new_gid != NOID && !ax_cred_in_group(c, new_gid)) return -AX_EPERM;
    return 0;
}

uint32_t ax_perm_apply_umask(uint32_t req_mode, uint32_t umask)
{
    return req_mode & ~(umask & 0777u) & (AX_S_IFMT | AX_S_PERMMASK);
}

void ax_perm_new_attr(const ax_cred *c, const ax_perm_attr *parent, uint32_t req_mode,
                      uint32_t umask, ax_perm_attr *out)
{
    out->mode = ax_perm_apply_umask(req_mode, umask);
    out->uid = c->uid;
    out->gid = (parent->mode & AX_S_ISGID) ? parent->gid : c->gid;
    if ((parent->mode & AX_S_ISGID) && (out->mode & AX_S_IFMT) == AX_S_IFDIR)
        out->mode |= AX_S_ISGID;
}

uint32_t ax_perm_chmod_result(const ax_cred *c, const ax_perm_attr *a, uint32_t new_mode)
{
    uint32_t m = new_mode & AX_S_PERMMASK;
    if ((m & AX_S_ISGID) && !ax_cred_has_cap(c, AX_CAP_FOWNER) && !ax_cred_in_group(c, a->gid))
        m &= ~AX_S_ISGID;
    return (a->mode & AX_S_IFMT) | m;
}

uint32_t ax_perm_clear_priv_on_write(const ax_cred *c, const ax_perm_attr *a)
{
    if (ax_cred_has_cap(c, AX_CAP_FOWNER) || is_dir(a)) return a->mode;
    uint32_t m = a->mode & ~AX_S_ISUID;
    if (m & 0010u) m &= ~AX_S_ISGID; /* setgid only meaningful with group x */
    return m;
}
