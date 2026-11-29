/* SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <string.h>
#include "../../../kernel/fs/perm/perm.h"

static int fails, runs;
#define CHECK(expr) do { runs++; if (!(expr)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); } } while (0)

static ax_cred user(uint32_t uid, uint32_t gid) { ax_cred c; memset(&c, 0, sizeof c); c.uid = uid; c.gid = gid; return c; }
static ax_perm_attr A(uint32_t mode, uint32_t uid, uint32_t gid) { ax_perm_attr a = { mode, uid, gid }; return a; }
#define EACCES (-AX_EACCES)
#define EPERM  (-AX_EPERM)

int main(void)
{
    ax_cred alice = user(1000, 100), bob = user(1001, 101), root = user(0, 0);
    ax_perm_attr f = A(AX_S_IFREG | 0640, 1000, 100);

    /* owner / group / other classes */
    CHECK(ax_perm_check(&alice, &f, AX_MAY_READ | AX_MAY_WRITE) == 0);
    CHECK(ax_perm_check(&alice, &f, AX_MAY_EXEC) == EACCES);
    ax_cred grp = user(1002, 100);
    CHECK(ax_perm_check(&grp, &f, AX_MAY_READ) == 0);
    CHECK(ax_perm_check(&grp, &f, AX_MAY_WRITE) == EACCES);
    CHECK(ax_perm_check(&bob, &f, AX_MAY_READ) == EACCES);
    /* owner class wins even when it denies and group would allow */
    ax_perm_attr g = A(AX_S_IFREG | 0070, 1000, 100);
    CHECK(ax_perm_check(&alice, &g, AX_MAY_READ) == EACCES);
    /* supplementary groups */
    ax_cred sup = user(1003, 999); sup.ngroups = 2; sup.groups[0] = 5; sup.groups[1] = 100;
    CHECK(ax_perm_check(&sup, &f, AX_MAY_READ) == 0);
    sup.ngroups = 1;
    CHECK(ax_perm_check(&sup, &f, AX_MAY_READ) == EACCES);
    /* oversized ngroups is clamped, not read out of bounds */
    sup.groups[1] = 0;
    sup.ngroups = 0xffffffffu;
    CHECK(ax_perm_check(&sup, &f, AX_MAY_READ) == EACCES);
    sup.groups[AX_CRED_MAX_GROUPS - 1] = 100;
    CHECK(ax_perm_check(&sup, &f, AX_MAY_READ) == 0);  /* last slot still honoured */
    /* bad args */
    CHECK(ax_perm_check(&alice, &f, 0) == -AX_EINVAL);
    CHECK(ax_perm_check(&alice, &f, 8) == -AX_EINVAL);
    CHECK(ax_perm_check(NULL, &f, 4) == -AX_EINVAL);

    /* root override */
    ax_perm_attr none = A(AX_S_IFREG | 0000, 1000, 100);
    CHECK(ax_perm_check(&root, &none, AX_MAY_READ | AX_MAY_WRITE) == 0);
    CHECK(ax_perm_check(&root, &none, AX_MAY_EXEC) == EACCES);   /* no x bit anywhere */
    ax_perm_attr x = A(AX_S_IFREG | 0100, 1000, 100);
    CHECK(ax_perm_check(&root, &x, AX_MAY_EXEC) == 0);
    ax_perm_attr d0 = A(AX_S_IFDIR | 0000, 1000, 100);
    CHECK(ax_perm_check(&root, &d0, AX_MAY_EXEC) == 0);          /* search dirs always */
    /* capability instead of uid 0 */
    ax_cred capd = user(2000, 2000); capd.caps = AX_CAP_DAC_OVERRIDE;
    CHECK(ax_perm_check(&capd, &none, AX_MAY_READ) == 0);

    /* directory ops */
    ax_perm_attr d = A(AX_S_IFDIR | 0755, 1000, 100);
    CHECK(ax_perm_may_lookup(&bob, &d) == 0);
    CHECK(ax_perm_may_create(&bob, &d) == EACCES);
    CHECK(ax_perm_may_create(&alice, &d) == 0);
    CHECK(ax_perm_may_lookup(&alice, &f) == -AX_EINVAL);    /* not a dir */

    /* sticky dir (/tmp) */
    ax_perm_attr tmp = A(AX_S_IFDIR | 01777, 0, 0);
    ax_perm_attr afile = A(AX_S_IFREG | 0666, 1000, 100);
    CHECK(ax_perm_may_delete(&alice, &tmp, &afile) == 0);
    CHECK(ax_perm_may_delete(&bob, &tmp, &afile) == EPERM);   /* sticky violation */
    ax_perm_attr nowx = A(AX_S_IFDIR | 0555, 0, 0);
    CHECK(ax_perm_may_delete(&alice, &nowx, &afile) == EACCES); /* no w on the directory */
    CHECK(ax_perm_may_delete(&root, &tmp, &afile) == 0);
    ax_perm_attr nostick = A(AX_S_IFDIR | 0777, 0, 0);
    CHECK(ax_perm_may_delete(&bob, &nostick, &afile) == 0);

    /* chmod / chown */
    CHECK(ax_perm_may_chmod(&alice, &f) == 0);
    CHECK(ax_perm_may_chmod(&bob, &f) == EPERM);
    CHECK(ax_perm_may_chmod(&root, &f) == 0);
    CHECK(ax_perm_may_chown(&root, &f, 5, 6) == 0);
    CHECK(ax_perm_may_chown(&alice, &f, 5, (uint32_t)-1) == EPERM);
    CHECK(ax_perm_may_chown(&alice, &f, (uint32_t)-1, 7) == EPERM);
    alice.ngroups = 1; alice.groups[0] = 7;
    CHECK(ax_perm_may_chown(&alice, &f, (uint32_t)-1, 7) == 0);
    CHECK(ax_perm_may_chown(&bob, &f, (uint32_t)-1, 101) == EPERM);

    /* umask and new-object attrs */
    CHECK(ax_perm_apply_umask(AX_S_IFREG | 0666, 022) == (AX_S_IFREG | 0644));
    CHECK(ax_perm_apply_umask(AX_S_IFREG | 0777, 0xFFFFFFFFu) == (AX_S_IFREG | 0000));
    CHECK(ax_perm_apply_umask(AX_S_IFREG | 07777, 0xFFFFFE00u) == (AX_S_IFREG | 07777));
    ax_perm_attr sg = A(AX_S_IFDIR | 02775, 1000, 100), n;
    ax_perm_new_attr(&bob, &sg, AX_S_IFDIR | 0777, 022, &n);
    CHECK(n.uid == 1001 && n.gid == 100 && (n.mode & AX_S_ISGID) && (n.mode & 0777) == 0755);
    ax_perm_new_attr(&bob, &sg, AX_S_IFREG | 0666, 022, &n);
    CHECK(n.gid == 100 && !(n.mode & AX_S_ISGID));
    ax_perm_new_attr(&bob, &d, AX_S_IFREG | 0666, 022, &n);
    CHECK(n.gid == 101);

    /* privilege clearing */
    ax_perm_attr su = A(AX_S_IFREG | 06755, 1000, 100);
    CHECK(ax_perm_clear_priv_on_write(&bob, &su) == (AX_S_IFREG | 0755));
    CHECK(ax_perm_clear_priv_on_write(&root, &su) == su.mode);
    ax_perm_attr o = A(AX_S_IFREG | 0644, 1000, 100);
    ax_cred other_grp = user(1000, 55);
    CHECK(ax_perm_chmod_result(&other_grp, &o, 02755) == (AX_S_IFREG | 0755));
    CHECK(ax_perm_chmod_result(&alice, &o, 02755) == (AX_S_IFREG | 02755));

    printf("%d checks, %d failed\n", runs, fails);
    return fails != 0;
}
