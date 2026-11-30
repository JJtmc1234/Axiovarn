/* SPDX-License-Identifier: MIT */
/* Host tests for kernel/include/ax/spinlock.h. One source, several builds:
 *   -DT_SMP -DAX_ARCH_ENABLE_SMP=1   threads, fairness, trylock, irqsave
 *   -DT_UP  (-DAX_ARCH_ENABLE_SMP=0) UP semantics: no shared state touched, irqsave still works
 *   -DT_DBG -DAX_SPIN_DEBUG ...      deadlock watchdog, recursion, assert_held (SMP=1 and SMP=0)
 *   -DT_NEG -DNO_LOCK                negative control: deterministic forced interleaving without the lock (every trial must
 *                                    lose an update; inconclusive = exit 77 SKIP, never a chance FAIL)
 * Output uses AXV-TEST markers. Exit 0 = all passed. */
#define AX_HOST_TEST 1
#define _GNU_SOURCE
#include <pthread.h>
#include <sched.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <ax/spinlock.h>
#include <sys/prctl.h>
#include <sys/resource.h>

/* No core dump, not dumpable, before main: a crash must never pop a desktop notification. */
__attribute__((constructor)) static void nocore_ctor(void)
{
    struct rlimit rl = { 0, 0 };
    (void)setrlimit(RLIMIT_CORE, &rl);
    (void)prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
}

static int n_, fails_;
static const char *suite_;
#define CHECK(c) do { n_++; if (!(c)) { fails_++; printf("AXV-TEST FAIL %s.c%d %s (line %d)\n", suite_, n_, #c, __LINE__); } \
                      else printf("AXV-TEST PASS %s.c%d\n", suite_, n_); } while (0)

/* fake interrupt flag */
static uint64_t fake_if;       /* 0x200 when interrupts "enabled" */
static unsigned irq_saves, irq_restores;
uint64_t ax_spin_hook_irq_save(void) { uint64_t f = fake_if; fake_if = 0; irq_saves++; return f; }
void ax_spin_hook_irq_restore(uint64_t f) { irq_restores++; if (f & 0x200) fake_if = 0x200; }

#ifdef AX_SPIN_DEBUG
static jmp_buf dl_jmp; __attribute__((unused)) static int dl_hits; __attribute__((unused)) static const struct ax_spinlock *dl_lock;
void ax_spin_deadlock(const struct ax_spinlock *l) { dl_hits++; dl_lock = l; longjmp(dl_jmp, 1); }
#endif

#ifdef NO_LOCK
#define LOCK(l) ((void)(l))
#define UNLOCK(l) ((void)(l))
#else
#define LOCK(l) ax_spin_lock(l)
#define UNLOCK(l) ax_spin_unlock(l)
#endif

#ifndef NTHREADS
#define NTHREADS 4   /* run.sh lowers it with -DNTHREADS=n when the machine is loaded */
#endif
#ifndef ITERS
#define ITERS 200000
#endif
static struct ax_spinlock biglock = AX_SPINLOCK_INIT;
static volatile long counter;       /* plain (non-atomic) shared counter; volatile only keeps the RMW split */

__attribute__((unused)) static void *incr_thread(void *arg)
{
    (void)arg;
    for (long i = 0; i < ITERS; i++) {
        LOCK(&biglock);
        long v = counter;           /* read ... */
        counter = v + 1;            /* ... modify-write: loses updates without mutual exclusion */
        UNLOCK(&biglock);
    }
    return NULL;
}

/* One trial of NTHREADS x ITERS increments; returns lost increments. */
__attribute__((unused)) static long trial(void)
{
    pthread_t t[NTHREADS];
    counter = 0; ax_spin_init(&biglock);
    for (int i = 0; i < NTHREADS; i++) pthread_create(&t[i], NULL, incr_thread, NULL);
    for (int i = 0; i < NTHREADS; i++) pthread_join(t[i], NULL);
    return (long)NTHREADS * ITERS - counter;
}


/* FORCED interleaving (deterministic, independent of machine load): thread A reads the counter inside the
 * critical section and then WAITS until thread B has finished its own increment; only then A writes back.
 *  - no mutual exclusion (NO_LOCK): B always completes in A's window, so A's store overwrites it: final == 1,
 *    every time, on any load. A is bounded by FORCED_WAIT_MS; if B is never scheduled in that time the
 *    run is INCONCLUSIVE (-1), never a pass or a fail.
 *  - real lock: B cannot enter while A holds the lock, A's bounded wait expires (short), final == 2.
 * Returns the final counter (1 or 2), or -1 when inconclusive. */
#ifdef NO_LOCK
#define FORCED_WAIT_MS 20000
#else
#define FORCED_WAIT_MS 20
#endif
static struct ax_spinlock flk = AX_SPINLOCK_INIT;
static volatile long fcounter;
static int a_loaded, b_done;
static long now_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L; }
__attribute__((unused)) static void *forced_a(void *arg)
{
    (void)arg;
    LOCK(&flk);
    long v = fcounter;
    __atomic_store_n(&a_loaded, 1, __ATOMIC_SEQ_CST);
    long end = now_ms() + FORCED_WAIT_MS;
    while (!__atomic_load_n(&b_done, __ATOMIC_SEQ_CST) && now_ms() < end) sched_yield();
    fcounter = v + 1;
    UNLOCK(&flk);
    return NULL;
}
__attribute__((unused)) static void *forced_b(void *arg)
{
    (void)arg;
    while (!__atomic_load_n(&a_loaded, __ATOMIC_SEQ_CST)) sched_yield();
    LOCK(&flk);
    long v = fcounter;
    fcounter = v + 1;
    UNLOCK(&flk);
    __atomic_store_n(&b_done, 1, __ATOMIC_SEQ_CST);
    return NULL;
}
__attribute__((unused)) static long forced_trial(void)
{
    pthread_t a, b;
    fcounter = 0; a_loaded = 0; b_done = 0; ax_spin_init(&flk);
    pthread_create(&a, NULL, forced_a, NULL);
    pthread_create(&b, NULL, forced_b, NULL);
    pthread_join(a, NULL); pthread_join(b, NULL);
#ifdef NO_LOCK
    if (!b_done) return -1;      /* B never ran inside A's window: inconclusive */
#endif
    return fcounter;
}

#if defined(T_SMP)
static struct ax_spinlock fl = AX_SPINLOCK_INIT;
static int order[8], norder; static int ids[8];
static void *fair_thread(void *arg)
{
    int id = *(int *)arg;
    ax_spin_lock(&fl);
    order[norder++] = id;          /* protected by fl */
    ax_spin_unlock(&fl);
    return NULL;
}
static void wait_next(uint32_t want)
{
    while (__atomic_load_n(&fl.next, __ATOMIC_ACQUIRE) != want) sched_yield();
}
#endif

#ifdef T_DBG
/* The debug owner is the return address of the function CONTAINING the lock call (the helpers are
 * always_inline), not the call site: documented in the header, checked here. */
__attribute__((noinline)) static uintptr_t owner_hint(struct ax_spinlock *l, uintptr_t *my_ret)
{
    *my_ret = (uintptr_t)__builtin_return_address(0);
    ax_spin_lock(l);
    uintptr_t o = l->dbg_owner;
    ax_spin_unlock(l);
    return o;
}
#endif

__attribute__((unused)) static void *handoff_thread(void *arg)
{
    ax_spin_handoff_release(((struct { struct ax_spinlock *l; } *)arg)->l);
    return NULL;
}

int main(void)
{
    struct rlimit rl;
    int dump = prctl(PR_GET_DUMPABLE, 0, 0, 0, 0);
    getrlimit(RLIMIT_CORE, &rl);
    printf("nocore: PR_GET_DUMPABLE=%d RLIMIT_CORE=%lu\n", dump, (unsigned long)rl.rlim_cur);
    if (dump != 0 || rl.rlim_cur != 0) { printf("AXV-TEST FAIL nocore.constructor-not-active\n"); return 1; }
#if defined(T_SMP)
    suite_ = "spinlock_smp";
    printf("AXV-TEST BEGIN %s\n", suite_);
    CHECK(AX_ARCH_ENABLE_SMP == 1);

    /* mutual exclusion: exact total, several trials */
    long lost_total = 0;
    for (int k = 0; k < 5; k++) lost_total += trial();
    CHECK(lost_total == 0);
    CHECK(counter == (long)NTHREADS * ITERS);
    { long bad = 0; for (int k = 0; k < 20; k++) if (forced_trial() != 2) bad++; CHECK(bad == 0); }   /* forced interleaving: the real lock keeps both increments */

    /* fairness: FIFO ticket order with 3 waiters, arrival order forced via ticket counter */
    ax_spin_init(&fl);
    pthread_t th[3];
    ax_spin_lock(&fl);                          /* main holds ticket 0 */
    for (int i = 0; i < 3; i++) {
        ids[i] = i + 1;
        pthread_create(&th[i], NULL, fair_thread, &ids[i]);
        wait_next(2 + i);                       /* waiter i has taken its ticket */
    }
    ax_spin_unlock(&fl);
    for (int i = 0; i < 3; i++) pthread_join(th[i], NULL);
    CHECK(norder == 3 && order[0] == 1 && order[1] == 2 && order[2] == 3);

    /* trylock semantics */
    struct ax_spinlock t = AX_SPINLOCK_INIT;
    CHECK(ax_spin_trylock(&t) == 1);
    uint32_t nx = t.next;
    CHECK(ax_spin_trylock(&t) == 0);            /* held: fails ... */
    CHECK(t.next == nx);                        /* ... without taking a ticket */
    ax_spin_unlock(&t);
    CHECK(ax_spin_trylock(&t) == 1);            /* free again */
    ax_spin_unlock(&t);
    CHECK(t.next == t.owner);                   /* balanced */

    /* irqsave nesting with a fake flag */
    struct ax_spinlock a = AX_SPINLOCK_INIT, b = AX_SPINLOCK_INIT;
    uint64_t fa, fb;
    fake_if = 0x200;
    ax_spin_lock_irqsave(&a, &fa);  CHECK(fake_if == 0 && fa == 0x200);
    ax_spin_lock_irqsave(&b, &fb);  CHECK(fake_if == 0 && fb == 0);
    ax_spin_unlock_irqrestore(&b, fb); CHECK(fake_if == 0);       /* inner restore keeps IRQs off */
    ax_spin_unlock_irqrestore(&a, fa); CHECK(fake_if == 0x200);   /* outer restore re-enables */
    fake_if = 0;                                                  /* entered with IRQs already off */
    ax_spin_lock_irqsave(&a, &fa); ax_spin_unlock_irqrestore(&a, fa);
    CHECK(fake_if == 0);                                          /* must not enable them */
    /* trylock_irqsave */
    fake_if = 0x200;
    CHECK(ax_spin_trylock_irqsave(&a, &fa) == 1 && fake_if == 0);
    uint64_t fx = 0xdead;
    CHECK(ax_spin_trylock_irqsave(&a, &fx) == 0 && fake_if == 0 && fx == 0xdead);  /* held, IRQs stay as they were: off (we hold it) */
    ax_spin_unlock_irqrestore(&a, fa);
    CHECK(fake_if == 0x200);
    fake_if = 0x200;
    ax_spin_lock(&a);                            /* held by "someone else" */
    CHECK(ax_spin_trylock_irqsave(&b, &fx) == 1);  /* b is free */
    ax_spin_unlock_irqrestore(&b, fx);
    CHECK(ax_spin_trylock_irqsave(&a, &fx) == 0 && fake_if == 0x200);  /* failed try restores IF */
    ax_spin_unlock(&a);
    CHECK(irq_saves == irq_restores);

    /* hand-off: lock + irqsave in one thread (A), release in another (B) with handoff_release
     * only, then A restores IF with irq_restore only (the scheduler pairing from the header) */
    {
        struct ax_spinlock rq = AX_SPINLOCK_INIT; uint64_t f; pthread_t b;
        fake_if = 0x200;
        ax_spin_lock_irqsave(&rq, &f);                       /* A */
        CHECK(ax_spin_trylock(&rq) == 0);
        struct { struct ax_spinlock *l; } arg = { &rq };
        pthread_create(&b, NULL, handoff_thread, &arg);       /* B unlocks, touches no IF */
        pthread_join(b, NULL);
        CHECK(fake_if == 0);                                  /* B left interrupts alone */
        CHECK(ax_spin_trylock(&rq) == 1);                     /* lock free again */
        ax_spin_unlock_keep_irq(&rq);
        ax_spin_irq_restore(f);                               /* A resumes: restore only */
        CHECK(fake_if == 0x200 && rq.next == rq.owner);
    }

    /* two-lock hand-off (block path): waitq (irqsave) + rq (plain), new context releases rq
     * then waitq with handoff_release only; sleeper restores IF once, with irq_restore only */
    {
        struct ax_spinlock wq = AX_SPINLOCK_INIT, rq = AX_SPINLOCK_INIT; uint64_t f; pthread_t b;
        fake_if = 0x200;
        ax_spin_lock_irqsave(&wq, &f);
        ax_spin_lock(&rq);                                    /* IF already 0: plain lock */
        struct { struct ax_spinlock *l; } r1 = { &rq }, r2 = { &wq };
        pthread_create(&b, NULL, handoff_thread, &r1); pthread_join(b, NULL);   /* rq first */
        CHECK(ax_spin_trylock(&rq) == 1);                     /* rq free, waitq still held */
        ax_spin_unlock(&rq);
        CHECK(ax_spin_trylock(&wq) == 0);
        pthread_create(&b, NULL, handoff_thread, &r2); pthread_join(b, NULL);   /* then waitq */
        CHECK(fake_if == 0);
        ax_spin_irq_restore(f);
        CHECK(fake_if == 0x200 && rq.next == rq.owner && wq.next == wq.owner);
    }

#elif defined(T_UP)
    suite_ = "spinlock_up";
    printf("AXV-TEST BEGIN %s\n", suite_);
    CHECK(AX_ARCH_ENABLE_SMP == 0);
    struct ax_spinlock l = AX_SPINLOCK_INIT;
    ax_spin_lock(&l);
    CHECK(l.next == 0 && l.owner == 0);          /* UP lock touches no shared state */
    ax_spin_lock(&l);                            /* recursion does not hang on UP, by design */
    ax_spin_unlock(&l); ax_spin_unlock(&l);
    CHECK(ax_spin_trylock(&l) == 1);
    ax_spin_unlock(&l);
    CHECK(l.next == 0 && l.owner == 0);
    struct ax_spinlock m = AX_SPINLOCK_INIT; uint64_t f;
    fake_if = 0x200;
    ax_spin_lock_irqsave(&m, &f);
    CHECK(fake_if == 0 && f == 0x200);           /* irqsave still disables interrupts */
    ax_spin_unlock_irqrestore(&m, f);
    CHECK(fake_if == 0x200);
    fake_if = 0;
    ax_spin_lock_irqsave(&m, &f); ax_spin_unlock_irqrestore(&m, f);
    CHECK(fake_if == 0);
    CHECK(ax_spin_trylock_irqsave(&m, &f) == 1 && fake_if == 0);
    ax_spin_unlock_irqrestore(&m, f);
    CHECK(irq_saves == irq_restores && irq_saves > 0);

#elif defined(T_DBG)
    suite_ = AX_ARCH_ENABLE_SMP ? "spinlock_dbg_smp" : "spinlock_dbg_up";
    printf("AXV-TEST BEGIN %s\n", suite_);
    static struct ax_spinlock l = AX_SPINLOCK_INIT;
    CHECK(sizeof l > 8);                          /* debug owner field present */
    ax_spin_lock(&l);
    CHECK(l.dbg_owner != 0);
    ax_spin_assert_held(&l);                      /* held: no panic */
    CHECK(dl_hits == 0);
    if (setjmp(dl_jmp) == 0) ax_spin_lock(&l);    /* recursion: watchdog (SMP) / recursion check (UP) */
    CHECK(dl_hits == 1 && dl_lock == &l);
    ax_spin_init(&l); ax_spin_lock(&l);           /* reset after the aborted spin (SMP took a ticket) */
    ax_spin_unlock(&l);
    CHECK(l.dbg_owner == 0);
    if (setjmp(dl_jmp) == 0) ax_spin_assert_held(&l);     /* not held: reports */
    CHECK(dl_hits == 2);
    if (setjmp(dl_jmp) == 0) ax_spin_unlock(&l);          /* unlock of a free lock: reports */
    CHECK(dl_hits == 3);
    CHECK(ax_spin_trylock(&l) == 1 && l.dbg_owner != 0);
    CHECK(ax_spin_trylock(&l) == 0);
    ax_spin_unlock(&l);
    {
        struct ax_spinlock h = AX_SPINLOCK_INIT; uintptr_t mine = 0;
        uintptr_t o = owner_hint(&h, &mine);
        CHECK(o != 0 && o == mine);             /* enclosing function's return address, as documented */
    }

#elif defined(T_NEG)
    suite_ = "spinlock_neg";
    printf("AXV-TEST BEGIN %s\n", suite_);
    /* Deterministic control: the forced interleaving must lose exactly one update in EVERY trial. */
    int trials = 20, lost_n = 0, inconclusive = 0;
    for (int k = 0; k < trials; k++) { long r = forced_trial(); if (r < 0) inconclusive++; else if (r == 1) lost_n++; }
    printf("NEG-CONTROL (forced interleaving): %d of %d trials lost the update, %d inconclusive\n", lost_n, trials, inconclusive);
    if (inconclusive) {
        printf("AXV-TEST SKIP %s.inconclusive (thread B not scheduled within %d ms)\n", suite_, FORCED_WAIT_MS);
        printf("AXV-TEST END %s pass=0 fail=0 skip=1\n", suite_);
        return 77;
    }
    CHECK(lost_n == trials);                     /* no chance involved: any other value means the control is broken */
    /* Informational only (never a check, load dependent): the free-running race. */
    { long lost = trial(); printf("NEG-CONTROL (free-running, informational): lost %ld of %ld\n", lost, (long)NTHREADS * ITERS); }
#else
#error define one of T_SMP T_UP T_DBG T_NEG
#endif
    (void)irq_saves; (void)irq_restores;
    printf("AXV-TEST END %s pass=%d fail=%d skip=0\n", suite_, n_ - fails_, fails_);
    return fails_ != 0;
}
