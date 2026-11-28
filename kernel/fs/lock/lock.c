/* SPDX-License-Identifier: GPL-3.0-only */
/* Axiovarn advisory locks. Original code, freestanding C. Semantics are documented in lock.h. */
#include "lock.h"

typedef struct lk lk;
typedef struct lkfile lkfile;
typedef struct lkwait lkwait;

struct lk {
    lk *next;
    uint64_t owner;
    int cls;
    int type;                 /* LK_RD / LK_WR */
    uint64_t start, end;      /* inclusive */
};

struct lkfile {
    lkfile *next;
    uint64_t dev, ino;
    lk *locks;
};

struct lkwait {               /* a blocked request, visible to the deadlock detector */
    lkwait *next;
    uint64_t owner, dev, ino;
    int cls, type;
    uint64_t start, end;
    uint64_t mark;
};

struct lockmgr {
    lkfile *files;
    lkwait *waiters;
    uint64_t gen;
    uint64_t rel;             /* bumped before every wake: the wait condition is a plain compare */
    char chan;                /* wait channel: every release wakes all waiters */
};

/* ---- range helpers (inclusive ends, LOCK_EOF = infinity) ---- */

static uint64_t succ(uint64_t e) { return e == LOCK_EOF ? LOCK_EOF : e + 1; }

static int overlaps(uint64_t as, uint64_t ae, uint64_t bs, uint64_t be)
{
    return as <= be && bs <= ae;
}

static int touches(uint64_t as, uint64_t ae, uint64_t bs, uint64_t be)
{
    return as <= succ(be) && bs <= succ(ae);
}

static int conflicts(int t1, int t2) { return t1 == LK_WR || t2 == LK_WR; }

/* ---- table ---- */

lockmgr *lockmgr_new(void)
{
    return ax_alloc(sizeof(lockmgr));
}

static void file_free_locks(lkfile *f)
{
    for (lk *l = f->locks; l;) {
        lk *n = l->next;
        ax_free(l);
        l = n;
    }
}

void lockmgr_free(lockmgr *m)
{
    if (!m) return;
    for (lkfile *f = m->files; f;) {
        lkfile *n = f->next;
        file_free_locks(f);
        ax_free(f);
        f = n;
    }
    for (lkwait *w = m->waiters; w;) {
        lkwait *n = w->next;
        ax_free(w);
        w = n;
    }
    ax_free(m);
}

static lkfile *file_find(lockmgr *m, uint64_t dev, uint64_t ino)
{
    for (lkfile *f = m->files; f; f = f->next)
        if (f->dev == dev && f->ino == ino) return f;
    return NULL;
}

static void file_drop_if_empty(lockmgr *m, lkfile *f)
{
    if (f->locks) return;
    for (lkfile **pp = &m->files; *pp; pp = &(*pp)->next) {
        if (*pp == f) {
            *pp = f->next;
            ax_free(f);
            return;
        }
    }
}

/* First conflicting lock for a request, preferring the lowest start. Skips the owner's own. */
static lk *find_conflict(lkfile *f, uint64_t owner, int cls, int type, uint64_t s, uint64_t e)
{
    lk *best = NULL;
    if (!f) return NULL;
    for (lk *l = f->locks; l; l = l->next) {
        if (l->cls != cls || l->owner == owner) continue;
        if (!overlaps(l->start, l->end, s, e) || !conflicts(l->type, type)) continue;
        if (!best || l->start < best->start) best = l;
    }
    return best;
}

/* ---- deadlock detection ---- */

/* Does a request (owner, range) wait, directly or through other waiters, on `target`? */
static int waits_on(lockmgr *m, uint64_t dev, uint64_t ino, uint64_t owner, int cls, int type,
                    uint64_t s, uint64_t e, uint64_t target)
{
    lkfile *f = file_find(m, dev, ino);
    if (!f) return 0;
    for (lk *l = f->locks; l; l = l->next) {
        if (l->cls != cls || l->owner == owner) continue;
        if (!overlaps(l->start, l->end, s, e) || !conflicts(l->type, type)) continue;
        if (l->owner == target) return 1;
        /* l->owner blocks us; is that owner itself blocked on something that leads to target? */
        for (lkwait *w = m->waiters; w; w = w->next) {
            if (w->owner != l->owner || w->mark == m->gen) continue;
            w->mark = m->gen;
            if (waits_on(m, w->dev, w->ino, w->owner, w->cls, w->type, w->start, w->end, target))
                return 1;
        }
    }
    return 0;
}

/* ---- applying a lock ---- */

static lk *spare_take(lk **spares)
{
    lk *l = *spares;
    *spares = l->next;
    return l;
}

/* Install (type, [s,e]) for owner, replacing/splitting/merging the owner's locks. Cannot fail:
 * the caller supplies spare nodes (2 are enough). */
static void apply(lkfile *f, uint64_t owner, int cls, int type, uint64_t s, uint64_t e, lk **spares)
{
    /* 1. carve [s,e] out of the owner's existing locks */
    for (lk *l = f->locks; l; l = l->next) {
        if (l->owner != owner || l->cls != cls || !overlaps(l->start, l->end, s, e)) continue;
        if (l->start < s && l->end > e) { /* the new range sits strictly inside: split in two */
            lk *right = spare_take(spares);
            right->owner = owner; right->cls = cls; right->type = l->type;
            right->start = e + 1; right->end = l->end;
            right->next = l->next;
            l->next = right;
            l->end = s - 1;
            break;
        } else if (l->start < s) {
            l->end = s - 1;
        } else if (l->end > e) {
            l->start = e + 1;
        } else {
            l->type = 0; /* fully covered: mark dead, swept below */
        }
    }
    /* 2. the new lock */
    if (type != LK_UN) {
        lk *n = spare_take(spares);
        n->owner = owner; n->cls = cls; n->type = type; n->start = s; n->end = e;
        n->next = f->locks;
        f->locks = n;
    }
    /* 3. sweep dead nodes and merge same-type neighbours of this owner */
    int again = 1;
    while (again) {
        again = 0;
        for (lk *a = f->locks; a && !again; a = a->next) {
            if (a->type == 0 || a->owner != owner || a->cls != cls) continue;
            for (lk *b = f->locks; b; b = b->next) {
                if (b == a || b->type != a->type || b->owner != owner || b->cls != cls) continue;
                if (!touches(a->start, a->end, b->start, b->end)) continue;
                if (b->start < a->start) a->start = b->start;
                if (b->end > a->end) a->end = b->end;
                b->type = 0;
                again = 1;
                break;
            }
        }
    }
    for (lk **pp = &f->locks; *pp;) {
        if ((*pp)->type == 0) {
            lk *dead = *pp;
            *pp = dead->next;
            ax_free(dead);
        } else {
            pp = &(*pp)->next;
        }
    }
}

static int spares_get(lk **spares, int n)
{
    *spares = NULL;
    for (int i = 0; i < n; i++) {
        lk *l = ax_alloc(sizeof *l);
        if (!l) {
            while (*spares) {
                lk *nx = (*spares)->next;
                ax_free(*spares);
                *spares = nx;
            }
            return -AX_ENOMEM;
        }
        l->next = *spares;
        *spares = l;
    }
    return 0;
}

static void spares_free(lk *spares)
{
    while (spares) {
        lk *n = spares->next;
        ax_free(spares);
        spares = n;
    }
}

typedef struct lctx { lockmgr *m; uint64_t rel; } lctx;

static void lm_wake(lockmgr *m)
{
    m->rel++;
    ax_wake(&m->chan);
}

/* ax_wait_until condition: the lock table changed (a release or downgrade happened) since the
 * waiter looked. One load and one compare, as the scheduler requires; the waiter then retries and
 * re-evaluates the real conflict itself. Sleepers are woken only through lm_wake. */
static int lock_ready(void *a)
{
    lctx *c = a;
    return c->m->rel != c->rel;
}

/* Core: set/replace/unlock one range for owner, blocking if asked. */
static int do_set(lockmgr *m, uint64_t dev, uint64_t ino, uint64_t owner, int cls, int type,
                  uint64_t s, uint64_t e, int wait)
{
    lkwait *w = NULL;
    int rc;
    for (;;) {
        /* Snapshot BEFORE evaluating the conflict: a release between the check and the sleep then
         * makes the wait condition true at once, so the wakeup cannot be lost. */
        uint64_t rel0 = m->rel;
        lkfile *f = file_find(m, dev, ino);
        if (type == LK_UN || !find_conflict(f, owner, cls, type, s, e)) {
            lk *spares;
            if ((rc = spares_get(&spares, type == LK_UN ? 1 : 2)) != 0) break;
            if (!f) {
                if (type == LK_UN) { /* nothing locked on this file */
                    spares_free(spares);
                    rc = 0;
                    break;
                }
                f = ax_alloc(sizeof *f);
                if (!f) {
                    spares_free(spares);
                    rc = -AX_ENOMEM;
                    break;
                }
                f->dev = dev;
                f->ino = ino;
                f->next = m->files;
                m->files = f;
            }
            apply(f, owner, cls, type, s, e, &spares);
            spares_free(spares);
            file_drop_if_empty(m, f);
            lm_wake(m); /* a release or downgrade may unblock others */
            rc = 0;
            break;
        }
        if (!wait) {
            rc = -AX_EAGAIN;
            break;
        }
        m->gen++;
        if (waits_on(m, dev, ino, owner, cls, type, s, e, owner)) {
            rc = -AX_EDEADLK;
            break;
        }
        if (!w) {
            w = ax_alloc(sizeof *w);
            if (!w) {
                rc = -AX_ENOMEM;
                break;
            }
            w->owner = owner; w->dev = dev; w->ino = ino;
            w->cls = cls; w->type = type; w->start = s; w->end = e;
            w->next = m->waiters;
            m->waiters = w;
        }
        lctx c = { m, rel0 };
        rc = ax_wait_until(&m->chan, lock_ready, &c);
        if (rc < 0) break;
    }
    if (w) {
        for (lkwait **pp = &m->waiters; *pp; pp = &(*pp)->next) {
            if (*pp == w) {
                *pp = w->next;
                break;
            }
        }
        ax_free(w);
    }
    return rc;
}

/* ---- public API ---- */

static int range_of(uint64_t start, uint64_t len, uint64_t *e)
{
    if (len == 0) {
        *e = LOCK_EOF;
        return 0;
    }
    if (len - 1 > LOCK_EOF - start) return -AX_EINVAL; /* start + len overflows */
    *e = start + len - 1;
    return 0;
}

int lock_posix_set(lockmgr *m, uint64_t dev, uint64_t ino, uint64_t owner,
                   int type, uint64_t start, uint64_t len, int wait)
{
    uint64_t e;
    if (type != LK_RD && type != LK_WR && type != LK_UN) return -AX_EINVAL;
    if (range_of(start, len, &e)) return -AX_EINVAL;
    return do_set(m, dev, ino, owner, LOCK_CLASS_POSIX, type, start, e, wait);
}

int lock_posix_get(lockmgr *m, uint64_t dev, uint64_t ino, uint64_t owner,
                   int type, uint64_t start, uint64_t len, lock_info *out)
{
    uint64_t e;
    if (type != LK_RD && type != LK_WR) return -AX_EINVAL;
    if (range_of(start, len, &e)) return -AX_EINVAL;
    lk *c = find_conflict(file_find(m, dev, ino), owner, LOCK_CLASS_POSIX, type, start, e);
    if (!c) {
        out->owner = 0;
        out->type = LK_UN;
        out->start = start;
        out->end = e;
    } else {
        out->owner = c->owner;
        out->type = c->type;
        out->start = c->start;
        out->end = c->end;
    }
    return 0;
}

int lock_flock(lockmgr *m, uint64_t dev, uint64_t ino, uint64_t owner, int op)
{
    int wait = !(op & AX_LOCK_NB);
    int kind = op & ~AX_LOCK_NB;
    int type;
    if (kind == AX_LOCK_SH) type = LK_RD;
    else if (kind == AX_LOCK_EX) type = LK_WR;
    else if (kind == AX_LOCK_UN) type = LK_UN;
    else return -AX_EINVAL;
    return do_set(m, dev, ino, owner, LOCK_CLASS_FLOCK, type, 0, LOCK_EOF, wait);
}

static void drop_owner_in_file(lkfile *f, uint64_t owner, int cls)
{
    for (lk **pp = &f->locks; *pp;) {
        if ((*pp)->owner == owner && (*pp)->cls == cls) {
            lk *dead = *pp;
            *pp = dead->next;
            ax_free(dead);
        } else {
            pp = &(*pp)->next;
        }
    }
}

void lock_release_owner_file(lockmgr *m, uint64_t dev, uint64_t ino, uint64_t owner, int cls)
{
    lkfile *f = file_find(m, dev, ino);
    if (!f) return;
    drop_owner_in_file(f, owner, cls);
    file_drop_if_empty(m, f);
    lm_wake(m);
}

void lock_release_owner(lockmgr *m, uint64_t owner, int cls)
{
    for (lkfile *f = m->files; f;) {
        lkfile *n = f->next;
        drop_owner_in_file(f, owner, cls);
        file_drop_if_empty(m, f);
        f = n;
    }
    lm_wake(m);
}

size_t lockmgr_lock_count(lockmgr *m)
{
    size_t n = 0;
    for (lkfile *f = m->files; f; f = f->next)
        for (lk *l = f->locks; l; l = l->next) n++;
    return n;
}

size_t lockmgr_file_count(lockmgr *m)
{
    size_t n = 0;
    for (lkfile *f = m->files; f; f = f->next) n++;
    return n;
}

size_t lockmgr_waiter_count(lockmgr *m)
{
    size_t n = 0;
    for (lkwait *w = m->waiters; w; w = w->next) n++;
    return n;
}
