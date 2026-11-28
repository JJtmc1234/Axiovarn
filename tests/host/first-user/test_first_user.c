/* SPDX-License-Identifier: MIT */
/* Host test of kernel/exec/first_user.c with fakes for the address space, loader, scheduler and ring-3 entry (HOST-TESTED only:
 * the real ring-3 entry is proven in tests/qemu/first-user). Checks every failure path returns its errno, destroys the aspace
 * EXACTLY once, never switches CR3 or creates a thread after a failure, and the success path order. */
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ax/exec.h>
#include <ax/paging.h>
#include <ax/sched.h>
#include <ax/usermode.h>
#include <ax/first_user.h>

static int npass, nfail;
#define CHECK(n, c) do { if (c) { printf("AXV-TEST PASS first_user.%s\n", n); npass++; } else { printf("AXV-TEST FAIL first_user.%s\n", n); nfail++; } } while (0)

static char seq[64]; static int nseq;
static void ev(char c) { if (nseq < 63) seq[nseq++] = c; seq[nseq] = 0; }
static int new_fail, destroys, switches, creates, starts, yields, enters, create_fail, load_ret, panics;
static uint64_t load_entry, load_sp, ent_entry, ent_sp;
static void (*thr_fn)(void *);
static jmp_buf park;
static int as_obj;

struct ax_aspace *ax_aspace_new(void) { ev('N'); return new_fail ? NULL : (struct ax_aspace *)&as_obj; }
void ax_aspace_destroy(struct ax_aspace *as) { (void)as; destroys++; ev('D'); }
void ax_aspace_switch(struct ax_aspace *as) { (void)as; switches++; ev('S'); }
int ax_exec_load_aspace(struct ax_aspace *as, const void *img, size_t len, const struct ax_exec_args *args, struct ax_exec_result *res)
{
    (void)as; (void)img; (void)len; (void)args; ev('L');
    memset(res, 0, sizeof *res); res->entry = load_entry; res->sp = load_sp;
    return load_ret;
}
static struct ax_thread fake_thr;
struct ax_thread *ax_thread_create_suspended(const char *n, void (*e)(void *), void *a) { (void)n; (void)a; creates++; ev('C'); thr_fn = e; return create_fail ? NULL : &fake_thr; }
void ax_thread_set_user(struct ax_thread *t, uint64_t fs) { (void)t; (void)fs; ev('U'); }
void ax_thread_start(struct ax_thread *t) { (void)t; starts++; ev('T'); }
void ax_sched_yield(void) { yields++; ev('Y'); longjmp(park, 1); }   /* the park loop calls this: leave it */
void ax_enter_user(uint64_t e, uint64_t s) { enters++; ent_entry = e; ent_sp = s; ev('E'); longjmp(park, 2); }
int printk(const char *f, ...) { (void)f; return 0; }
void ax_panic(const char *f, ...) { (void)f; panics++; longjmp(park, 3); }

static const uint8_t img[1] = { 0 };
#define GOOD_ENTRY 0x401040ULL
#define GOOD_SP 0x7fffffffee80ULL
static void reset(void) { nseq = 0; seq[0] = 0; new_fail = destroys = switches = creates = starts = yields = enters = create_fail = load_ret = panics = 0; load_entry = GOOD_ENTRY; load_sp = GOOD_SP; thr_fn = 0; }
static int run(const void *p, size_t n)
{
    int r = 0x7777;
    if (setjmp(park) == 0) r = ax_first_user_boot(p, n);   /* returns on failure; on success leaves through the fake yield */
    return r;
}

int main(void)
{
    printf("AXV-TEST BEGIN first_user\n");
    reset(); int r = run(NULL, 1);   CHECK("null_image_einval_nothing_called", r == -22 && nseq == 0);
    reset(); r = run(img, 0);        CHECK("zero_len_einval_nothing_called", r == -22 && nseq == 0);
    reset(); new_fail = 1; r = run(img, 1); CHECK("aspace_new_fail_enomem_no_destroy", r == -12 && !strcmp(seq, "N") && destroys == 0);
    int errs[] = { -8, -7, -12, -11, -5 };
    for (unsigned i = 0; i < sizeof errs / sizeof *errs; i++) {
        char n[64]; reset(); load_ret = errs[i]; r = run(img, 1);
        snprintf(n, sizeof n, "load_error_%d_returned_destroyed_once", errs[i]);
        CHECK(n, r == errs[i] && !strcmp(seq, "NLD") && destroys == 1 && switches == 0 && creates == 0 && starts == 0);
    }
    struct { const char *name; uint64_t entry, sp; } bad[] = {
        { "entry_kernel_half", 0xffffffff80001000ULL, GOOD_SP }, { "entry_noncanonical", 0x0001000000000000ULL, GOOD_SP },
        { "entry_below_user_min", 0x1000, GOOD_SP }, { "entry_at_user_max", 0x00007FFFFFFFF000ULL, GOOD_SP },
        { "sp_kernel_half", GOOD_ENTRY, 0xffff800000000000ULL }, { "sp_unaligned", GOOD_ENTRY, GOOD_SP + 8 }, { "sp_zero", GOOD_ENTRY, 0 } };
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) {
        char n[64]; reset(); load_entry = bad[i].entry; load_sp = bad[i].sp; r = run(img, 1);
        snprintf(n, sizeof n, "%s_einval_destroyed_once", bad[i].name);
        CHECK(n, r == -22 && !strcmp(seq, "NLD") && destroys == 1 && switches == 0 && creates == 0);
    }
    reset(); create_fail = 1; r = run(img, 1);
    CHECK("thread_fail_enomem_destroyed_once_no_switch", r == -12 && !strcmp(seq, "NLCD") && destroys == 1 && switches == 0 && starts == 0);
    /* success: order N L C U S T then park loop (Y); never returns, never destroys */
    reset(); r = run(img, 1);
    CHECK("success_never_returns_order_NLCUSTY", r == 0x7777 && !strcmp(seq, "NLCUSTY") && destroys == 0 && yields == 1);
    CHECK("success_switch_before_start", strchr(seq, 'S') < strchr(seq, 'T'));
    /* the init thread entry wrapper enters ring 3 with the loader's entry and sp; if enter ever returned it would panic */
    if (thr_fn && setjmp(park) == 0) thr_fn(NULL);
    CHECK("init_thread_enters_ring3_with_entry_and_sp", enters == 1 && ent_entry == GOOD_ENTRY && ent_sp == GOOD_SP && panics == 0);
    printf("AXV-TEST END first_user\n# pass=%d fail=%d\n", npass, nfail);
    return nfail ? 1 : 0;
}
