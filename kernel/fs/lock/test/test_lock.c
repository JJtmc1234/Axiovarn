/* SPDX-License-Identifier: MIT */
/* Host unit tests for kernel/fs/lock. Not kernel tests. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lock.h"
#include "host_alloc.h"

static int checks, failures;
#define EQ(a, b) do { long long _a = (long long)(a), _b = (long long)(b); checks++; \
    if (_a != _b) { failures++; printf("  FAIL line %d: %s == %lld, want %lld\n", __LINE__, #a, _a, _b); } } while (0)

/* scheduler stand-in */
static int (*wait_hook)(void);
static int waits, wakes;
int ax_wait_until(void *chan, int (*cond)(void *), void *arg)
{
    (void)chan;
    if (cond(arg)) return 0;
    waits++;
    if (!wait_hook || waits > 50) return -AX_EINTR;
    return wait_hook();
}
void ax_wake(void *chan) { (void)chan; wakes++; }

#define D 1
#define F1 100
#define F2 200
static lockmgr *m;

static void fresh(void)
{
    m = lockmgr_new();
    wait_hook = NULL;
    waits = 0;
}

static void done(void)
{
    lockmgr_free(m);
    EQ(host_outstanding, 0);
    host_outstanding = 0;
}

static int px(uint64_t o, int t, uint64_t s, uint64_t l) { return lock_posix_set(m, D, F1, o, t, s, l, 0); }

static void t_flock(void)
{
    fresh();
    EQ(lock_flock(m, D, F1, 1, AX_LOCK_SH | AX_LOCK_NB), 0);
    EQ(lock_flock(m, D, F1, 2, AX_LOCK_SH | AX_LOCK_NB), 0);
    EQ(lock_flock(m, D, F1, 3, AX_LOCK_EX | AX_LOCK_NB), -AX_EAGAIN);
    EQ(lock_flock(m, D, F2, 3, AX_LOCK_EX | AX_LOCK_NB), 0); /* other file is independent */
    EQ(lock_flock(m, D, F1, 1, AX_LOCK_EX | AX_LOCK_NB), -AX_EAGAIN); /* 2 still holds SH */
    EQ(lock_flock(m, D, F1, 2, AX_LOCK_UN), 0);
    EQ(lock_flock(m, D, F1, 1, AX_LOCK_EX | AX_LOCK_NB), 0); /* sole holder upgrades */
    EQ(lock_flock(m, D, F1, 2, AX_LOCK_SH | AX_LOCK_NB), -AX_EAGAIN);
    EQ(lock_flock(m, D, F1, 1, AX_LOCK_SH | AX_LOCK_NB), 0); /* downgrade */
    EQ(lock_flock(m, D, F1, 2, AX_LOCK_SH | AX_LOCK_NB), 0);
    /* failed nonblocking conversion keeps the old lock */
    EQ(lock_flock(m, D, F1, 1, AX_LOCK_EX | AX_LOCK_NB), -AX_EAGAIN);
    EQ(lock_flock(m, D, F1, 3, AX_LOCK_EX | AX_LOCK_NB), -AX_EAGAIN); /* 1 still holds SH */
    EQ(lock_flock(m, D, F1, 1, 0), -AX_EINVAL);
    EQ(lock_flock(m, D, F1, 1, AX_LOCK_SH | AX_LOCK_EX), -AX_EINVAL);
    EQ(lock_flock(m, D, F1, 9, AX_LOCK_UN), 0); /* unlock without a lock is fine */
    lock_release_owner_file(m, D, F1, 1, LOCK_CLASS_FLOCK);
    lock_release_owner_file(m, D, F1, 2, LOCK_CLASS_FLOCK);
    EQ(lock_flock(m, D, F1, 3, AX_LOCK_EX | AX_LOCK_NB), 0);
    EQ(lockmgr_file_count(m), 2);
    lock_release_owner(m, 3, LOCK_CLASS_FLOCK);
    EQ(lockmgr_file_count(m), 0);
    /* flock and POSIX locks do not interact, even for the same owner number */
    EQ(lock_flock(m, D, F1, 5, AX_LOCK_EX | AX_LOCK_NB), 0);
    EQ(px(6, LK_WR, 0, 0), 0);
    EQ(px(5, LK_WR, 0, 0), -AX_EAGAIN); /* only against POSIX owner 6 */
    done();
}

static void t_posix_basic(void)
{
    fresh();
    EQ(px(1, LK_RD, 0, 10), 0);
    EQ(px(2, LK_RD, 5, 10), 0);          /* readers share */
    EQ(px(3, LK_WR, 9, 1), -AX_EAGAIN);  /* byte 9 is read locked */
    EQ(px(3, LK_WR, 14, 2), -AX_EAGAIN); /* byte 14 is read locked by owner 2 */
    EQ(px(3, LK_WR, 15, 5), 0);          /* [15,19] is free */
    EQ(px(1, LK_WR, 15, 1), -AX_EAGAIN); /* and now held by owner 3 */
    done();
}

static void t_posix_ranges(void)
{
    fresh();
    lock_info li;
    EQ(px(1, LK_WR, 0, 10), 0);
    EQ(lock_posix_get(m, D, F1, 2, LK_RD, 5, 1, &li), 0);
    EQ(li.type, LK_WR); EQ(li.owner, 1); EQ(li.start, 0); EQ(li.end, 9);
    EQ(lock_posix_get(m, D, F1, 2, LK_RD, 10, 5, &li), 0);
    EQ(li.type, LK_UN);
    EQ(lock_posix_get(m, D, F1, 1, LK_WR, 0, 0, &li), 0); /* own locks never conflict */
    EQ(li.type, LK_UN);
    /* adjacent same-type locks merge */
    EQ(px(1, LK_WR, 10, 10), 0);
    EQ(lockmgr_lock_count(m), 1);
    EQ(lock_posix_get(m, D, F1, 2, LK_RD, 0, 0, &li), 0);
    EQ(li.start, 0); EQ(li.end, 19);
    /* re-typing the middle splits into three */
    EQ(px(1, LK_RD, 5, 5), 0);
    EQ(lockmgr_lock_count(m), 3);
    EQ(px(2, LK_RD, 5, 5), 0);           /* the read piece is shareable now */
    EQ(px(2, LK_RD, 4, 1), -AX_EAGAIN);  /* byte 4 is still write locked */
    EQ(px(2, LK_UN, 5, 5), 0);
    /* unlock a hole in the middle: two pieces remain */
    EQ(px(1, LK_UN, 5, 5), 0);
    EQ(lockmgr_lock_count(m), 2);
    /* filling the hole with the original type merges back */
    EQ(px(1, LK_WR, 5, 5), 0);
    EQ(lockmgr_lock_count(m), 1);
    /* unlock a prefix and a suffix */
    EQ(px(1, LK_UN, 0, 3), 0);
    EQ(px(1, LK_UN, 15, 10), 0);
    EQ(lock_posix_get(m, D, F1, 2, LK_RD, 0, 0, &li), 0);
    EQ(li.start, 3); EQ(li.end, 14);
    /* len 0 means to EOF, and also covers everything beyond */
    EQ(px(1, LK_RD, 100, 0), 0);
    EQ(lock_posix_get(m, D, F1, 2, LK_WR, 1000000, 1, &li), 0);
    EQ(li.type, LK_RD); EQ(li.end, LOCK_EOF);
    EQ(px(1, LK_UN, 0, 0), 0);          /* unlock everything */
    EQ(lockmgr_lock_count(m), 0);
    EQ(lockmgr_file_count(m), 0);
    EQ(px(1, LK_UN, 0, 0), 0);          /* idempotent */
    /* invalid arguments */
    EQ(px(1, 99, 0, 1), -AX_EINVAL);
    EQ(px(1, LK_WR, UINT64_MAX, 2), -AX_EINVAL);   /* start + len overflows */
    EQ(px(1, LK_WR, UINT64_MAX, 1), 0);            /* the very last byte is fine */
    EQ(lock_posix_get(m, D, F1, 2, LK_UN, 0, 1, &li), -AX_EINVAL);
    /* a range ending at the top does not wrap when merging */
    EQ(px(1, LK_WR, UINT64_MAX - 1, 1), 0);
    EQ(lockmgr_lock_count(m), 1);
    /* different types adjacent: not merged */
    EQ(px(1, LK_RD, 0, 5), 0);
    EQ(px(1, LK_WR, 5, 5), 0);
    EQ(lockmgr_lock_count(m), 3);
    done();
}

/* Random single-owner operations against a per-byte model; the manager must stay normalized. */
static void t_model_one_owner(void)
{
    enum { N = 48 };
    fresh();
    int model[N] = {0};
    unsigned long long seed = 777;
#define RND() (seed = seed * 6364136223846793005ULL + 1442695040888963407ULL, (unsigned)(seed >> 33))
    int bad = 0;
    for (int it = 0; it < 3000; it++) {
        unsigned s = RND() % N, l = 1 + RND() % 10;
        if (s + l > N) l = N - s;
        int t = 1 + (int)(RND() % 3); /* RD, WR, UN */
        if (px(1, t, s, l) != 0) bad++;
        for (unsigned i = s; i < s + l; i++) model[i] = (t == LK_UN) ? 0 : t;
        /* compare with probes from another owner */
        for (int i = 0; i < N; i++) {
            lock_info li;
            lock_posix_get(m, D, F1, 2, LK_WR, i, 1, &li);
            int seen = (li.type == LK_UN) ? 0 : li.type;
            if (seen != model[i]) bad++;
        }
        /* normalized: one lock per maximal run of equal nonzero type */
        size_t runs = 0;
        for (int i = 0; i < N; i++)
            if (model[i] && (i == 0 || model[i - 1] != model[i])) runs++;
        if (lockmgr_lock_count(m) != runs) bad++;
    }
    EQ(bad, 0);
    done();
}

/* Random operations by three owners, nonblocking; conflicts predicted by the model. */
static void t_model_many_owners(void)
{
    enum { N = 32, O = 3 };
    fresh();
    int model[O][N];
    memset(model, 0, sizeof model);
    unsigned long long seed = 4242;
    int bad = 0, refused = 0;
    for (int it = 0; it < 4000; it++) {
        int o = (int)(RND() % O);
        unsigned s = RND() % N, l = 1 + RND() % 8;
        if (s + l > N) l = N - s;
        int t = 1 + (int)(RND() % 3);
        int conflict = 0;
        if (t != LK_UN)
            for (int p = 0; p < O; p++)
                for (unsigned i = s; i < s + l; i++)
                    if (p != o && model[p][i] && (model[p][i] == LK_WR || t == LK_WR)) conflict = 1;
        int rc = px((uint64_t)o + 1, t, s, l);
        if (conflict) {
            if (rc != -AX_EAGAIN) bad++;
            refused++;
        } else {
            if (rc != 0) bad++;
            for (unsigned i = s; i < s + l; i++) model[o][i] = (t == LK_UN) ? 0 : t;
        }
        /* each owner's locks are normalized and match the model */
        size_t runs = 0;
        for (int p = 0; p < O; p++)
            for (int i = 0; i < N; i++)
                if (model[p][i] && (i == 0 || model[p][i - 1] != model[p][i])) runs++;
        if (lockmgr_lock_count(m) != runs) bad++;
        /* exclusion invariant: no byte is write locked by one owner and held by another */
        for (int i = 0; i < N; i++) {
            int w = 0, any = 0;
            for (int p = 0; p < O; p++) {
                if (model[p][i] == LK_WR) w++;
                if (model[p][i]) any++;
            }
            if (w > 1 || (w == 1 && any > 1)) bad++;
        }
    }
    EQ(bad, 0);
    EQ(refused > 200, 1); /* the test really did exercise conflicts */
    done();
}

/* ---- blocking and deadlock ---- */
static int stage;
static int h_unlock_a(void)
{
    lock_posix_set(m, D, F1, 1, LK_UN, 0, 0, 0); /* "A" releases while B sleeps */
    return 0;
}

static int h_deadlock_2(void)
{
    /* B is asleep waiting for A's [0,9]; now A asks for B's [10,19] and would complete a cycle */
    stage = lock_posix_set(m, D, F1, 1, LK_WR, 10, 10, 1);
    return -AX_EINTR; /* cancel B's wait */
}

static int h_chain_3(void)
{
    if (stage == 0) { /* inside A's wait (A waits for B): B asks for C's range */
        stage = 1;
        int rc = lock_posix_set(m, D, F1, 2, LK_WR, 20, 10, 1);
        stage = 100 + (rc == -AX_EINTR ? 1 : 0);
        return -AX_EINTR;
    }
    if (stage == 1) { /* inside B's wait (B waits for C): C asks for A's range: cycle */
        stage = 2;
        int rc = lock_posix_set(m, D, F1, 3, LK_WR, 0, 10, 1);
        EQ(rc, -AX_EDEADLK);
        return -AX_EINTR;
    }
    return -AX_EINTR;
}

static int h_no_cycle(void)
{
    /* A waits on B; C now wants A's range. B is not waiting, so no deadlock: C waits too. */
    int rc = lock_posix_set(m, D, F1, 3, LK_WR, 0, 5, 1);
    stage = (rc == -AX_EINTR) ? 7 : rc; /* C slept (hook returned EINTR) instead of EDEADLK */
    return -AX_EINTR;
}

static int h_flock_up(void)
{
    stage = lock_flock(m, D, F1, 2, AX_LOCK_EX); /* B also upgrades: classic conversion deadlock */
    return -AX_EINTR;
}

/* A release lands after the waiter found its conflict but before it sleeps (here: during the
 * allocation of its wait record). The counter snapshot was taken before the conflict check, so the
 * condition is already true and the waiter retries instead of sleeping forever. */
static void h_release_in_window(void)
{
    host_alloc_hook = NULL;
    lock_release_owner(m, 1, LOCK_CLASS_POSIX);
}

static void t_wake_window(void)
{
    fresh();
    EQ(px(1, LK_WR, 0, 10), 0);
    host_alloc_hook = h_release_in_window;
    wait_hook = NULL;                               /* a real sleep would return -AX_EINTR */
    EQ(lock_posix_set(m, D, F1, 2, LK_WR, 5, 2, 1), 0);
    EQ(waits, 0);                                   /* never slept */
    EQ(lockmgr_waiter_count(m), 0);
    EQ(lockmgr_lock_count(m), 1);
    host_alloc_hook = NULL;
    lock_release_owner(m, 2, LOCK_CLASS_POSIX);
    done();
}

static void t_blocking(void)
{
    fresh();
    /* blocked request is granted once the holder lets go */
    EQ(px(1, LK_WR, 0, 10), 0);
    wait_hook = h_unlock_a;
    EQ(lock_posix_set(m, D, F1, 2, LK_WR, 5, 2, 1), 0);
    EQ(waits, 1);
    EQ(lockmgr_waiter_count(m), 0);
    EQ(lockmgr_lock_count(m), 1);
    lock_release_owner(m, 2, LOCK_CLASS_POSIX);

    /* interrupted wait: no lock, no waiter left behind */
    EQ(px(1, LK_WR, 0, 10), 0);
    wait_hook = NULL;
    EQ(lock_posix_set(m, D, F1, 2, LK_RD, 0, 1, 1), -AX_EINTR);
    EQ(lockmgr_waiter_count(m), 0);
    EQ(lockmgr_lock_count(m), 1);
    lock_release_owner(m, 1, LOCK_CLASS_POSIX);

    /* two-party deadlock */
    EQ(px(1, LK_WR, 0, 10), 0);
    EQ(px(2, LK_WR, 10, 10), 0);
    stage = 0;
    waits = 0;
    wait_hook = h_deadlock_2;
    EQ(lock_posix_set(m, D, F1, 2, LK_WR, 0, 10, 1), -AX_EINTR);
    EQ(stage, -AX_EDEADLK);
    EQ(lockmgr_waiter_count(m), 0);
    lock_release_owner(m, 1, LOCK_CLASS_POSIX);
    lock_release_owner(m, 2, LOCK_CLASS_POSIX);

    /* three-party cycle A -> B -> C -> A */
    EQ(px(1, LK_WR, 0, 10), 0);   /* A */
    EQ(px(2, LK_WR, 10, 10), 0);  /* B */
    EQ(px(3, LK_WR, 20, 10), 0);  /* C */
    stage = 0;
    waits = 0;
    wait_hook = h_chain_3;
    EQ(lock_posix_set(m, D, F1, 1, LK_WR, 10, 10, 1), -AX_EINTR); /* A wants B's range */
    EQ(stage >= 100, 1);
    EQ(lockmgr_waiter_count(m), 0);
    lock_release_owner(m, 1, LOCK_CLASS_POSIX);
    lock_release_owner(m, 2, LOCK_CLASS_POSIX);
    lock_release_owner(m, 3, LOCK_CLASS_POSIX);

    /* no false positive: a chain that is not a cycle must simply wait */
    EQ(px(1, LK_WR, 0, 10), 0);
    EQ(px(2, LK_WR, 10, 10), 0);
    stage = 0;
    waits = 0;
    wait_hook = h_no_cycle;
    EQ(lock_posix_set(m, D, F1, 1, LK_WR, 10, 5, 1), -AX_EINTR);
    EQ(stage, 7);
    EQ(lockmgr_waiter_count(m), 0);
    lock_release_owner(m, 1, LOCK_CLASS_POSIX);
    lock_release_owner(m, 2, LOCK_CLASS_POSIX);

    /* flock: two holders upgrading at once */
    EQ(lock_flock(m, D, F1, 1, AX_LOCK_SH), 0);
    EQ(lock_flock(m, D, F1, 2, AX_LOCK_SH), 0);
    stage = 0;
    waits = 0;
    wait_hook = h_flock_up;
    EQ(lock_flock(m, D, F1, 1, AX_LOCK_EX), -AX_EINTR);
    EQ(stage, -AX_EDEADLK);
    EQ(lockmgr_waiter_count(m), 0);
    lock_release_owner(m, 1, LOCK_CLASS_FLOCK);
    lock_release_owner(m, 2, LOCK_CLASS_FLOCK);
    EQ(lockmgr_file_count(m), 0);
    done();
}

/* ---- allocation failure: nothing leaks, a failed operation changes nothing ---- */
static void scenario_oom(void)
{
    lockmgr *mm = lockmgr_new();
    if (!mm) return;
    m = mm;
    int ops[][4] = { { 1, LK_WR, 0, 10 }, { 1, LK_RD, 3, 2 }, { 2, LK_RD, 20, 5 }, { 1, LK_UN, 4, 1 },
                     { 1, LK_WR, 10, 5 }, { 2, LK_UN, 0, 0 }, { 1, LK_UN, 0, 0 } };
    for (size_t i = 0; i < sizeof ops / sizeof *ops; i++) {
        size_t before = lockmgr_lock_count(mm);
        int rc = lock_posix_set(mm, D, F1, (uint64_t)ops[i][0], ops[i][1], (uint64_t)ops[i][2],
                                (uint64_t)ops[i][3], 0);
        if (rc == -AX_ENOMEM) EQ(lockmgr_lock_count(mm), before);
    }
    lock_flock(mm, D, F2, 9, AX_LOCK_EX | AX_LOCK_NB);
    lockmgr_free(mm);
}

static void t_oom(void)
{
    long leaked = 0;
    for (long k = 0; k < 80; k++) {
        host_fail_after = k;
        scenario_oom();
        host_fail_after = -1;
        if (host_outstanding != 0) { leaked++; host_outstanding = 0; }
    }
    EQ(leaked, 0);
}

int main(void)
{
    struct { const char *name; void (*fn)(void); } tests[] = {
        { "flock", t_flock }, { "posix basic", t_posix_basic }, { "posix ranges", t_posix_ranges },
        { "model: one owner", t_model_one_owner }, { "model: three owners", t_model_many_owners },
        { "wake window", t_wake_window }, { "blocking + deadlock", t_blocking }, { "oom injection", t_oom },
    };
    for (size_t i = 0; i < sizeof tests / sizeof *tests; i++) {
        int before = failures;
        tests[i].fn();
        printf("%-22s %s\n", tests[i].name, failures == before ? "ok" : "FAILED");
    }
    printf("lock: %d checks, %d failures\n", checks, failures);
    fflush(stdout);
    return failures != 0;
}
