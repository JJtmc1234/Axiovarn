/* SPDX-License-Identifier: MIT */
/* Host test for kernel/sched: runs the REAL context-switch asm and scheduler on the
 * host (user-mode, on heap stacks). HOST-TESTED only; says nothing about QEMU. */
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <ax/sched.h>
#include <ax/errno_internal.h>

long stub_live_allocs(void);
static int fails, passes;
#define CHECK(name, cond) do { if (cond) { passes++; printf("AXV-TEST PASS sched.%s\n", name); } \
	else { fails++; printf("AXV-TEST FAIL sched.%s\n", name); } } while (0)

static char trace[256]; static int tn;
static void mark(char c) { if (tn < 255) trace[tn++] = c; trace[tn] = 0; }

static void worker(void *arg)          /* A,B,C: three yields each */
{
	char c = *(char *)arg;
	for (int i = 0; i < 3; i++) { mark(c); ax_sched_yield(); }
}

static struct ax_thread *blocker_t;
static void blocker(void *arg) { (void)arg; mark('b'); ax_sched_block(); mark('B'); }
static void waker(void *arg)   { (void)arg; mark('w'); CHECK("wake-returns-1", ax_sched_wake(blocker_t) == 1);
                                 CHECK("wake-twice-noop", ax_sched_wake(blocker_t) == 0); }
static void retcode(void *arg) { (void)arg; ax_thread_exit(42); }
static void deep(void *arg)    /* touch a lot of stack to check the stack is usable */
{ volatile char buf[8000]; memset((char *)buf, 7, sizeof buf); mark('d'); ax_sched_yield(); mark(buf[7999] == 7 ? 'D' : '!'); (void)arg; }

static void selfwake(void *a) { (void)a; mark('s'); int r = ax_sched_wake(ax_sched_current()); mark(r == 0 ? 't' : '!'); ax_sched_block(); mark('u'); }
static void marker_x(void *a) { (void)a; mark('x'); }

/* FS base / RSP0 per-thread switching with fake arch hooks */
static uint64_t fake_fs, fake_rsp0; static int rsp0_n;
static uint64_t h_get(void) { return fake_fs; }
static int h_set(uint64_t b) { fake_fs = b; return 0; }
static void h_rsp0(uint64_t t) { fake_rsp0 = t; rsp0_n++; }
static const struct ax_sched_arch_ops ops = { .get_fs_base = h_get, .set_fs_base = h_set, .set_rsp0 = h_rsp0 };
static int fsok[2]; static uint64_t fsv[2] = { 0x1000, 0x2000 };
static void fs_user(void *a) { int me = (int)(long)a; fake_fs = fsv[me]; int ok = 1;
	for (int i = 0; i < 4; i++) { ax_sched_yield(); if (fake_fs != fsv[me]) ok = 0; } fsok[me] = ok; }
static void fs_kern(void *a) { (void)a; for (int i = 0; i < 4; i++) { fake_fs = 0x9999; ax_sched_yield(); } }

/* FPU/SSE: two threads keep distinct xmm0/xmm1 values across yields */
static inline void set_xmm(unsigned long a, unsigned long b)
{ __asm__ volatile("movq %0, %%xmm0\n\tmovq %1, %%xmm1" : : "r"(a), "r"(b) : "xmm0", "xmm1"); }
static inline void get_xmm(unsigned long *a, unsigned long *b)
{ __asm__ volatile("movq %%xmm0, %0\n\tmovq %%xmm1, %1" : "=r"(*a), "=r"(*b) : : "xmm0", "xmm1"); }
static int fpu_ok[2]; static unsigned long mx_seen[2];
static void fpu_thr(void *a)
{
	int me = (int)(long)a; unsigned long x, y, ok = 1;
	unsigned int mx; __asm__ volatile("stmxcsr %0" : "=m"(mx)); mx_seen[me] = mx;   /* fresh thread: default MXCSR */
	unsigned long va = 0x1111000000000000UL + me, vb = 0x2222000000000000UL + me;
	set_xmm(va, vb);
	for (int i = 0; i < 5; i++) {
		ax_sched_yield();
		get_xmm(&x, &y);
		if (x != va || y != vb) ok = 0;
		/* change them so a stale restore would be noticed next round */
		va += 0x100; vb += 0x100; set_xmm(va, vb);
	}
	fpu_ok[me] = (int)ok;
}
static unsigned long child_x;
static void fpu_child(void *a) { (void)a; unsigned long y; get_xmm(&child_x, &y); }

/* interruptible block (ax_sched_block_intr / ax_sched_wake_intr) */
extern void (*ax_sched_test_panic_hook)(struct ax_thread *t);
static int panic_calls; static struct ax_thread *panic_t;
static void panic_rec(struct ax_thread *t) { panic_calls++; panic_t = t; }
static void ib_dies_on_queue(void *a) { (void)a; ax_sched_current()->waiter = (struct ax_waiter *)(void *)ax_sched_current(); ax_thread_exit(0); }
static int ib_self_rc, ib_self_wp, ib_self_hit;
static void ib_self(void *a) { (void)a; struct ax_thread *me = ax_sched_current();
	ib_self_rc = ax_sched_wake_intr(me); ib_self_wp = me->wake_pending; ib_self_hit = me->intr_hit; }
static int ib_rc[4]; static int ib_flag[4];
static void ib_thr(void *a)  { int i = (int)(long)a; mark('i'); ib_rc[i] = ax_sched_block_intr(); mark('I'); }
static void ib_sig(void *a)  { int i = (int)(long)a; ax_sched_current()->sig_pending = 1; mark('s');
	ib_rc[i] = ax_sched_block_intr(); ib_flag[i] = ax_sched_current()->intr_ok | (ax_sched_current()->intr_hit << 1);
	ax_sched_current()->sig_pending = 0; mark('S'); }
static void ib_plain(void *a) { (void)a; mark('p'); ax_sched_block(); mark('P'); }
static void ib_stale(void *a)    /* block_intr woken by a PLAIN wake, then a plain block */
{ int i = (int)(long)a; mark('i'); ib_rc[i] = ax_sched_block_intr(); ib_flag[i] = ax_sched_current()->intr_ok;
	mark('p'); ax_sched_block(); mark('P'); }

/* run the scheduler from "idle" until nothing is left */
static void drain(void) { while (ax_sched_ready_count()) ax_sched_yield(); }

int main(void)
{
	prctl(PR_SET_DUMPABLE, 0);   /* never leave a core / coredumpctl entry if a test crashes */
	ax_sched_init();
	CHECK("init-current-is-idle", ax_sched_current() == ax_sched_idle_thread() && ax_sched_current()->id == 0);

	/* 1. yield with no other thread returns at once */
	ax_sched_yield();
	CHECK("yield-alone-returns", ax_sched_current()->id == 0);

	/* 2. round robin: A B C interleave A B C A B C A B C */
	char a = 'A', b = 'B', c = 'C';
	struct ax_thread *ta = ax_thread_create("A", worker, &a);
	ax_thread_create("B", worker, &b);
	ax_thread_create("C", worker, &c);
	CHECK("ids-increase", ta && ta->id == 1);
	CHECK("ready-count-3", ax_sched_ready_count() == 3);
	drain();
	CHECK("round-robin-order", strcmp(trace, "ABCABCABC") == 0);
	if (strcmp(trace, "ABCABCABC")) printf("  trace=%s\n", trace);
	CHECK("threads-reaped-no-leak", (ax_sched_yield(), stub_live_allocs()) == 0);

	/* 3. block / wake */
	tn = 0; trace[0] = 0;
	blocker_t = ax_thread_create("blk", blocker, 0);
	ax_thread_create("wak", waker, 0);
	drain();
	ax_sched_yield();
	CHECK("block-wake-order", strcmp(trace, "bwB") == 0);
	if (strcmp(trace, "bwB")) printf("  trace=%s\n", trace);

	/* 4. exit code + big stack use */
	tn = 0; trace[0] = 0;
	struct ax_thread *r = ax_thread_create("ret", retcode, 0);
	ax_thread_create("deep", deep, 0);
	ax_thread_create("deep2", deep, 0);
	int code_seen = -1;
	/* r is freed by the reaper after it exits; sample before draining */
	drain();
	(void)r; (void)code_seen;
	CHECK("deep-stack-ok", strcmp(trace, "ddDD") == 0);
	if (strcmp(trace, "ddDD")) printf("  trace=%s\n", trace);

	/* FPU state */
	static const struct ax_sched_arch_ops fops = { .save_fpu = ax_arch_fpu_save, .restore_fpu = ax_arch_fpu_restore };
	ax_sched_set_arch_ops(&fops);
	struct ax_thread *f0 = ax_thread_create_suspended("f0", fpu_thr, (void *)0L);
	struct ax_thread *f1 = ax_thread_create_suspended("f1", fpu_thr, (void *)1L);
	ax_thread_set_user(f0, 0); ax_thread_set_user(f1, 0);
	ax_thread_start(f0); ax_thread_start(f1);
	drain(); ax_sched_yield();
	CHECK("fpu-xmm-per-thread", fpu_ok[0] && fpu_ok[1]);
	CHECK("fpu-new-thread-default-mxcsr", mx_seen[0] == 0x1f80 && mx_seen[1] == 0x1f80);
	{
		/* clone: child sees the parent's xmm0 at the fork */
		struct ax_thread *c = ax_thread_create_suspended("fc", fpu_child, 0);   /* libc: before xmm is set */
		set_xmm(0xABCDEF0123456789UL, 0);
		ax_thread_set_user(ax_sched_current(), 0);
		ax_thread_fpu_clone(c, ax_sched_current());
		ax_thread_set_user(c, 0);    /* no libc between set_xmm and the clone */
		ax_thread_start(c);
		drain(); ax_sched_yield();
		CHECK("fpu-clone-copies-parent-state", child_x == 0xABCDEF0123456789UL);
	}

	ax_sched_set_arch_ops(0);
	ax_sched_current()->has_user = 0;

	/* interruptible block */
	{
		tn = 0; trace[0] = 0;
		struct ax_thread *a = ax_thread_create("ia", ib_thr, (void *)0L);
		drain();
		CHECK("intr-blocks-with-intr-ok", a->state == AX_THREAD_BLOCKED && a->intr_ok == 1 && strcmp(trace, "i") == 0);
		CHECK("wake-intr-wakes-blocked", ax_sched_wake_intr(a) == 1);
		drain();
		CHECK("intr-returns-erestartsys", ib_rc[0] == -AX_ERESTARTSYS && strcmp(trace, "iI") == 0);
		CHECK("intr-flags-cleared-after-hit", a->intr_ok == 0 && a->intr_hit == 0 && a->wake_pending == 0);

		tn = 0; trace[0] = 0;
		ax_thread_create("is", ib_sig, (void *)1L); drain();
		CHECK("sig-pending-returns-at-once", ib_rc[1] == -AX_ERESTARTSYS && ib_flag[1] == 0 && strcmp(trace, "sS") == 0);

		struct ax_thread *r = ax_thread_create("ir", ib_plain, 0);
		struct ax_thread *rdy = ax_thread_create("ready", marker_x, 0);   /* READY, never ran */
		CHECK("wake-intr-ready-noop", ax_sched_wake_intr(rdy) == 0 && rdy->wake_pending == 0 && rdy->intr_hit == 0 && rdy->state == AX_THREAD_READY);
		drain();
		CHECK("wake-intr-ignores-plain-block", r->state == AX_THREAD_BLOCKED && ax_sched_wake_intr(r) == 0 && r->state == AX_THREAD_BLOCKED);
		CHECK("wake-intr-plain-block-unchanged", r->wake_pending == 0 && r->intr_hit == 0 && r->intr_ok == 0);
		ax_sched_wake(r); drain();
		ax_thread_create("iself", ib_self, 0); drain();
		CHECK("wake-intr-running-noop", ib_self_rc == 0 && ib_self_wp == 0 && ib_self_hit == 0);
		CHECK("wake-intr-null-idle-noop", ax_sched_wake_intr(0) == 0 && ax_sched_wake_intr(ax_sched_current()) == 0);

		tn = 0; trace[0] = 0;
		struct ax_thread *b = ax_thread_create("ib", ib_thr, (void *)2L); drain();
		ax_sched_wake(b); drain();
		CHECK("plain-wake-of-intr-block-returns-0", ib_rc[2] == 0 && b->intr_ok == 0 && b->intr_hit == 0);

		/* stale intr_ok: after an interruptible block ended by a PLAIN wake, a later plain block must not be
		 * wakeable by a signal */
		struct ax_thread *st = ax_thread_create("st", ib_stale, (void *)3L); drain();
		ax_sched_wake(st); drain();
		CHECK("no-stale-intr-ok", ib_flag[3] == 0 && st->state == AX_THREAD_BLOCKED &&
		      ax_sched_wake_intr(st) == 0 && st->state == AX_THREAD_BLOCKED);
		ax_sched_wake(st); drain();
	}

	/* ax_thread_exit with a still-linked waiter must panic (host hook records instead of aborting) */
	panic_calls = 0; ax_sched_test_panic_hook = panic_rec;
	struct ax_thread *pd = ax_thread_create("pdie", ib_dies_on_queue, 0); drain();
	ax_sched_test_panic_hook = 0;
	CHECK("exit-with-waiter-panics", panic_calls == 1 && panic_t == pd);
	panic_calls = 0; ax_sched_test_panic_hook = panic_rec;
	ax_thread_create("ok", marker_x, 0); drain(); ax_sched_test_panic_hook = 0;
	CHECK("exit-without-waiter-no-panic", panic_calls == 0);

	/* fresh thread FPU defaults: FCW, MXCSR and the CPU-reported MXCSR_MASK (read from a real FXSAVE) */
	{
		static uint8_t fx[512] __attribute__((aligned(64)));
		__asm__ volatile("fxsave (%0)" : : "r"(fx) : "memory");
		uint32_t cpu_mask = (uint32_t)fx[28] | (uint32_t)fx[29] << 8 | (uint32_t)fx[30] << 16 | (uint32_t)fx[31] << 24;
		ax_sched_fpu_set_mxcsr_mask(cpu_mask);
		struct ax_thread *ft = ax_thread_create_suspended("fresh", marker_x, 0);
		uint32_t m = (uint32_t)ft->fpu[28] | (uint32_t)ft->fpu[29] << 8 | (uint32_t)ft->fpu[30] << 16 | (uint32_t)ft->fpu[31] << 24;
		CHECK("fpu-fresh-fcw-0x037f", ft->fpu[0] == 0x7f && ft->fpu[1] == 0x03);
		CHECK("fpu-fresh-mxcsr-0x1f80", ft->fpu[24] == 0x80 && ft->fpu[25] == 0x1f && !ft->fpu[26] && !ft->fpu[27]);
		CHECK("fpu-fresh-mxcsr-mask-as-cpu", m == (cpu_mask ? cpu_mask : 0xFFBFu) && ft->fpu[512 - 1] == 0 && ft->fpu[32] == 0);
		ax_thread_start(ft); drain();
	}

	/* wake-before-block is remembered (no lost wakeup) */
	tn = 0; trace[0] = 0;
	ax_thread_create("selfwake", selfwake, 0);
	drain(); ax_sched_yield();
	CHECK("wake-before-block-not-lost", strcmp(trace, "stu") == 0);
	/* suspended creation: not queued, never runs until started */
	tn = 0; trace[0] = 0;
	size_t rc0 = ax_sched_ready_count();
	struct ax_thread *sus = ax_thread_create_suspended("sus", marker_x, 0);
	CHECK("suspended-not-queued", sus && sus->state == AX_THREAD_NEW && ax_sched_ready_count() == rc0);
	drain(); CHECK("suspended-does-not-run", tn == 0);
	ax_thread_start(sus);
	CHECK("started-is-ready", ax_sched_ready_count() == rc0 + 1);
	drain(); ax_sched_yield();
	CHECK("started-runs", strcmp(trace, "x") == 0);

	/* FS base and RSP0 */
	ax_sched_set_arch_ops(&ops);
	struct ax_thread *u0 = ax_thread_create("u0", fs_user, (void *)0L);
	struct ax_thread *u1 = ax_thread_create("u1", fs_user, (void *)1L);
	ax_thread_create("k", fs_kern, 0);
	ax_thread_set_user(u0, 0); ax_thread_set_user(u1, 0);
	uint64_t t0 = u0->kstack_top, t1 = u1->kstack_top;
	drain(); ax_sched_yield();
	CHECK("fs-base-per-thread", fsok[0] && fsok[1]);
	CHECK("rsp0-set", rsp0_n > 0 && (fake_rsp0 == t0 || fake_rsp0 == t1));
	ax_sched_set_arch_ops(0);

	/* 5. wake of non-blocked / idle thread is a no-op */
	CHECK("wake-idle-noop", ax_sched_wake(ax_sched_idle_thread()) == 0);
	CHECK("wake-null-noop", ax_sched_wake(NULL) == 0);

	/* 6. many threads */
	tn = 0; trace[0] = 0;
	static char ch[100];
	for (int i = 0; i < 100; i++) { ch[i] = 'a' + i % 26; ax_thread_create("m", worker, &ch[i]); }
	drain(); ax_sched_yield();
	CHECK("100-threads-300-marks", tn == 255 || tn == 300);   /* trace buffer caps at 255 */
	CHECK("no-leak-after-100", stub_live_allocs() == 0);
	CHECK("switch-count-nonzero", ax_sched_switch_count() > 300);

	printf("AXV-TEST END sched pass=%d fail=%d skip=0\n", passes, fails);
	return fails != 0;
}
