/* SPDX-License-Identifier: GPL-3.0-only */
/* In-kernel scheduler self-test for QEMU. Prints AXV-TEST markers on serial
 * (docs/DECISIONS.md format) and, if requested, exits QEMU through isa-debug-exit
 * (0x10 = pass, 0x11 = fail; QEMU status 33 / 35). L05-W08.
 *
 * No allocator needed: thread structs and stacks come from static pools in THIS
 * file only (ax_thread_create_static). Cooperative scheduling only; timer
 * preemption (W09 preempt.c) needs L04's timer and is not exercised here.
 *
 * Enable without touching main.c: build with CFLAGS=-DAX_SCHED_SELFTEST LDFLAGS=--wrap=kmain
 * (tests/qemu/sched.sh). __wrap_kmain at the bottom replaces kmain.
 */
#include <ax/sched.h>
#include <ax/printk.h>
#include <ax/sched_selftest.h>
#include <ax/cpu_fpu.h>
#include <ax/errno_internal.h>

#define MAX_T   32
#define STK     8192
static struct ax_thread tpool[MAX_T];
static unsigned char spool[MAX_T][STK] __attribute__((aligned(16)));
static int tused;   /* spare slots: MAX_T must cover every thread above */

static struct ax_thread *spawn(const char *name, void (*fn)(void *), void *arg)
{
	if (tused >= MAX_T) return 0;
	int i = tused++;
	return ax_thread_create_static(&tpool[i], spool[i], STK, name, fn, arg);
}

static int pass, fail;
static char trace[64]; static int tn;
static void mark(char c) { if (tn < 63) { trace[tn++] = c; trace[tn] = 0; } }
static void tclear(void) { tn = 0; trace[0] = 0; }

static void result(const char *name, int ok)
{
	printk("AXV-TEST %s sched.%s\n", ok ? "PASS" : "FAIL", name);
	if (ok) pass++; else fail++;
}
static int streq(const char *a, const char *b)
{ while (*a && *a == *b) { a++; b++; } return *a == *b; }

/* --- three workers, each yields 3 times and counts its own runs --- */
static int runs[3];
struct wa { char c; int idx; };
static void worker(void *arg)
{
	struct wa *w = arg;
	for (int i = 0; i < 3; i++) { mark(w->c); runs[w->idx]++; ax_sched_yield(); }
}

/* --- block / wake --- */
static struct ax_thread *blk;
static int wake1 = -1, wake2 = -1;
static void blocker(void *arg) { (void)arg; mark('b'); ax_sched_block(); mark('B'); }
static void waker(void *arg)   { (void)arg; mark('w'); wake1 = ax_sched_wake(blk); wake2 = ax_sched_wake(blk); }

/* --- stack integrity across switches --- */
static int deep_ok[2];
static void deep(void *arg)
{
	int me = (int)(long)arg;
	volatile unsigned char buf[4000];
	for (unsigned i = 0; i < sizeof buf; i++) buf[i] = (unsigned char)(i + me);
	ax_sched_yield();
	int ok = 1;
	for (unsigned i = 0; i < sizeof buf; i++) if (buf[i] != (unsigned char)(i + me)) ok = 0;
	deep_ok[me] = ok;
}

/* --- ping-pong with block/wake --- */
static struct ax_thread *pa, *pb;
static int turn, rounds;
static void ping(void *arg)
{
	(void)arg;
	for (int i = 0; i < 5; i++) {
		while (turn != 0) ax_sched_block();
		printk("ping %d\n", i); rounds++; mark('p');
		turn = 1; ax_sched_wake(pb);
	}
}
static void pong(void *arg)
{
	(void)arg;
	for (int i = 0; i < 5; i++) {
		while (turn != 1) ax_sched_block();
		printk("pong %d\n", i); rounds++; mark('P');
		turn = 0; ax_sched_wake(pa);
	}
}

/* --- wake before block is remembered; suspended threads do not run until started --- */
static void selfwake(void *a) { (void)a; mark('s'); int r = ax_sched_wake(ax_sched_current()); mark(r == 0 ? 't' : '!'); ax_sched_block(); mark('u'); }
static void marker_x(void *a) { (void)a; mark('x'); }

/* --- interruptible block --- */
static int ib_rc[3]; static int ib_flag;
static void ib_thr(void *a)   { int i = (int)(long)a; mark('i'); ib_rc[i] = ax_sched_block_intr(); mark('I'); }
static void ib_sig(void *a)   { (void)a; ax_sched_current()->sig_pending = 1; mark('s'); ib_rc[2] = ax_sched_block_intr();
	ax_sched_current()->sig_pending = 0; mark('S'); }
static void ib_stale(void *a) { (void)a; mark('i'); ax_sched_block_intr(); ib_flag = ax_sched_current()->intr_ok; mark('p'); ax_sched_block(); mark('P'); }

/* --- FPU/SSE: per-thread xmm state (eager FXSAVE/FXRSTOR) --- */
static inline void set_xmm(uint64_t a, uint64_t b)
{ __asm__ volatile("movq %0, %%xmm0\n\tmovq %1, %%xmm1" : : "r"(a), "r"(b) : "xmm0", "xmm1"); }
static inline void get_xmm(uint64_t *a, uint64_t *b)
{ __asm__ volatile("movq %%xmm0, %0\n\tmovq %%xmm1, %1" : "=r"(*a), "=r"(*b) : : "xmm0", "xmm1"); }
static int fpu_init_rc = -1;
static int fpu_ok[2]; static uint32_t fpu_mxcsr[2]; static uint64_t fpu_child_x;
static void fpu_thr(void *arg)
{
	int me = (int)(long)arg; uint64_t x, y; int ok = 1;
	uint32_t mx; __asm__ volatile("stmxcsr %0" : "=m"(mx)); fpu_mxcsr[me] = mx;
	uint64_t va = 0x1111000000000000ULL + me, vb = 0x2222000000000000ULL + me;
	set_xmm(va, vb);
	for (int i = 0; i < 5; i++) {
		ax_sched_yield();
		get_xmm(&x, &y);
		if (x != va || y != vb) ok = 0;
		va += 0x100; vb += 0x100; set_xmm(va, vb);
	}
	fpu_ok[me] = ok;
}
static void fpu_child(void *arg) { (void)arg; uint64_t y; get_xmm(&fpu_child_x, &y); }
/* --- FS base (musl TLS) and RSP0 are per-thread: switched through ax_sched_arch_ops --- */
#define MSR_FS_BASE 0xC0000100u
static inline uint64_t rdmsr_(uint32_t m)
{ uint32_t lo, hi; __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(m)); return ((uint64_t)hi << 32) | lo; }
static inline void wrmsr_(uint32_t m, uint64_t v)
{ __asm__ volatile("wrmsr" : : "c"(m), "a"((uint32_t)v), "d"((uint32_t)(v >> 32))); }
static uint64_t hook_get_fs(void) { return rdmsr_(MSR_FS_BASE); }
static int hook_set_fs(uint64_t b) { wrmsr_(MSR_FS_BASE, b); return 0; }
static uint64_t last_rsp0; static int rsp0_calls;
static void hook_rsp0(uint64_t top) { last_rsp0 = top; rsp0_calls++; }
static const struct ax_sched_arch_ops real_ops = { .get_fs_base = hook_get_fs, .set_fs_base = hook_set_fs, .set_rsp0 = hook_rsp0 };

static int fs_ok[2], fs_seen[2]; static uint64_t fs_val[2] = { 0x11110000ULL, 0x22220000ULL };
static void fs_user(void *arg)
{
	int me = (int)(long)arg;
	wrmsr_(MSR_FS_BASE, fs_val[me]);          /* like arch_prctl(ARCH_SET_FS) */
	int ok = 1;
	for (int i = 0; i < 4; i++) {
		ax_sched_yield();                     /* other user thread + the clobberer run here */
		if (rdmsr_(MSR_FS_BASE) != fs_val[me]) ok = 0;
		fs_seen[me]++;
	}
	fs_ok[me] = ok;
}
static void fs_clobber(void *arg)             /* kernel thread: must not leak FS into user threads */
{
	(void)arg;
	for (int i = 0; i < 4; i++) { wrmsr_(MSR_FS_BASE, 0x9999000ULL); ax_sched_yield(); }
}

/* Runs the other threads from idle until every one has exited or blocked. */
static void drain(void) { while (ax_sched_ready_count()) ax_sched_yield(); ax_sched_yield(); }

int ax_sched_selftest(void)
{
	pass = fail = 0;
	printk("AXV-TEST BEGIN sched\n");
	ax_sched_init();
	result("init-current-is-idle", ax_sched_current() == ax_sched_idle_thread()
	       && ax_sched_current()->id == 0);

	ax_sched_yield();                            /* nothing else READY: returns at once */
	result("yield-alone-returns", ax_sched_current()->id == 0);

	static struct wa wa_[3] = { {'A', 0}, {'B', 1}, {'C', 2} };
	tclear();
	for (int i = 0; i < 3; i++) spawn("w", worker, &wa_[i]);
	result("ready-count-3", ax_sched_ready_count() == 3);
	drain();
	result("round-robin-order", streq(trace, "ABCABCABC"));
	result("per-thread-run-counts", runs[0] == 3 && runs[1] == 3 && runs[2] == 3);
	result("exited-threads-are-zombies", tpool[0].state == AX_THREAD_ZOMBIE
	       && tpool[1].state == AX_THREAD_ZOMBIE && tpool[2].state == AX_THREAD_ZOMBIE);

	tclear();
	blk = spawn("blk", blocker, 0);
	spawn("wak", waker, 0);
	drain();
	result("block-wake-order", streq(trace, "bwB"));
	result("wake-semantics", wake1 == 1 && wake2 == 0);

	spawn("deep0", deep, (void *)0L);
	spawn("deep1", deep, (void *)1L);
	drain();
	result("stack-contents-preserved", deep_ok[0] && deep_ok[1]);

	tclear(); turn = 0; rounds = 0;
	pa = spawn("ping", ping, 0);
	pb = spawn("pong", pong, 0);
	drain();
	result("ping-pong-10-rounds", rounds == 10 && streq(trace, "pPpPpPpPpP"));

	result("cpu-fpu-init", fpu_init_rc == 0);   /* L04 ax_cpu_fpu_init(): CR0.EM=0, CR4.OSFXSR/OSXMMEXCPT */
	ax_sched_arch_bind();                      /* x86 glue: FXSAVE/FXRSTOR (FS/RSP0 hooks only with W12 headers) */
	struct ax_thread *f0 = spawn("f0", fpu_thr, (void *)0L);
	struct ax_thread *f1 = spawn("f1", fpu_thr, (void *)1L);
	ax_thread_set_user(f0, 0); ax_thread_set_user(f1, 0);   /* user-context threads get FPU save/restore */
	drain();
	result("fpu-xmm-per-thread", fpu_ok[0] && fpu_ok[1]);
	result("fpu-new-thread-default-mxcsr", fpu_mxcsr[0] == 0x1f80 && fpu_mxcsr[1] == 0x1f80);
	{
		int i = tused++;
		struct ax_thread *c = ax_thread_init_static(&tpool[i], spool[i], STK, "fc", fpu_child, 0);
		set_xmm(0xABCDEF0123456789ULL, 0);
		ax_thread_set_user(ax_sched_current(), 0);
		ax_thread_fpu_clone(c, ax_sched_current());
		ax_thread_set_user(c, 0);
		ax_thread_start(c);
		drain();
		result("fpu-clone-copies-parent-state", fpu_child_x == 0xABCDEF0123456789ULL);
	}
	ax_sched_set_arch_ops(0);
	ax_sched_current()->has_user = 0;

	tclear();
	{
		struct ax_thread *a = spawn("ia", ib_thr, (void *)0L); drain();
		int blocked = a->state == AX_THREAD_BLOCKED && a->intr_ok == 1;
		int woke = ax_sched_wake_intr(a); drain();
		result("intr-wake-returns-erestartsys", blocked && woke == 1 && ib_rc[0] == -AX_ERESTARTSYS && a->intr_ok == 0 && a->intr_hit == 0);
		tclear(); spawn("is", ib_sig, 0); drain();
		result("intr-sig-pending-returns-at-once", ib_rc[2] == -AX_ERESTARTSYS && streq(trace, "sS"));
		tclear(); struct ax_thread *r = spawn("ir", ib_thr, (void *)1L); drain();
		ax_sched_wake(r); drain();
		result("intr-plain-wake-returns-0", ib_rc[1] == 0 && r->intr_ok == 0);
		tclear(); struct ax_thread *st = spawn("st", ib_stale, 0); drain();
		ax_sched_wake(st); drain();      /* ends block_intr by a plain wake; st now sits in a plain block */
		result("intr-no-stale-intr-ok", ib_flag == 0 && st->state == AX_THREAD_BLOCKED && ax_sched_wake_intr(st) == 0 && st->state == AX_THREAD_BLOCKED);
		ax_sched_wake(st); drain();
	}

	{
		static uint8_t fx[512] __attribute__((aligned(64)));
		__asm__ volatile("fxsave (%0)" : : "r"(fx) : "memory");     /* boot FXSAVE: read the CPU's MXCSR_MASK */
		uint32_t cpu_mask = (uint32_t)fx[28] | (uint32_t)fx[29] << 8 | (uint32_t)fx[30] << 16 | (uint32_t)fx[31] << 24;
		ax_sched_fpu_set_mxcsr_mask(cpu_mask);
		int i = tused++;
		struct ax_thread *ft = ax_thread_init_static(&tpool[i], spool[i], STK, "fresh", marker_x, 0);
		uint32_t m = (uint32_t)ft->fpu[28] | (uint32_t)ft->fpu[29] << 8 | (uint32_t)ft->fpu[30] << 16 | (uint32_t)ft->fpu[31] << 24;
		result("fpu-fresh-fcw-0x037f", ft->fpu[0] == 0x7f && ft->fpu[1] == 0x03);
		result("fpu-fresh-mxcsr-0x1f80", ft->fpu[24] == 0x80 && ft->fpu[25] == 0x1f && !ft->fpu[26] && !ft->fpu[27]);
		result("fpu-fresh-mxcsr-mask-as-cpu", m == (cpu_mask ? cpu_mask : 0xFFBFu) && m != 0);
		ax_thread_start(ft); drain();
	}

	tclear();
	spawn("selfwake", selfwake, 0);
	drain();
	result("wake-before-block-not-lost", streq(trace, "stu"));

	tclear();
	{
		size_t rc0 = ax_sched_ready_count();
		int i = tused++;
		struct ax_thread *sus = ax_thread_init_static(&tpool[i], spool[i], STK, "sus", marker_x, 0);
		result("suspended-not-queued", sus && sus->state == AX_THREAD_NEW && ax_sched_ready_count() == rc0);
		drain();
		result("suspended-does-not-run", tn == 0 && sus->state == AX_THREAD_NEW);
		ax_thread_start(sus);
		result("started-is-ready", ax_sched_ready_count() == rc0 + 1);
		drain();
		result("started-runs", streq(trace, "x"));
	}

	ax_sched_set_arch_ops(&real_ops);
	{
		struct ax_thread *u0 = spawn("fs0", fs_user, (void *)0L);
		struct ax_thread *u1 = spawn("fs1", fs_user, (void *)1L);
		spawn("clobber", fs_clobber, 0);
		ax_thread_set_user(u0, 0); ax_thread_set_user(u1, 0);
		rsp0_calls = 0; last_rsp0 = 0;
		drain();
		result("fs-base-per-thread", fs_ok[0] && fs_ok[1] && fs_seen[0] == 4 && fs_seen[1] == 4);
		result("fs-base-saved-in-thread", u0->fs_base == fs_val[0] && u1->fs_base == fs_val[1]);
		result("rsp0-set-on-user-switch", rsp0_calls > 0 && (last_rsp0 == u0->kstack_top || last_rsp0 == u1->kstack_top));
		result("rsp0-never-set-for-kernel-thread", u0->kstack_top != 0 && last_rsp0 != tpool[tused - 1].kstack_top);
	}
	ax_sched_set_arch_ops(0);

	/* Counters recomputed independently: switches must at least cover every handoff. */
	result("switch-counter-plausible", ax_sched_switch_count() >= 20);
	printk("AXV-TEST END sched pass=%d fail=%d skip=0\n", pass, fail);
	return fail != 0;
}

#ifdef AX_SCHED_SELFTEST
#include <ax/serial.h>
void __wrap_kmain(void)
{
	serial_init();
	printk("Axiovarn kernel booted (sched selftest build)\n");
	ax_sched_selftest_main();
}
#endif

static inline void outb_(uint16_t p, uint8_t v) { __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(p)); }

void ax_sched_selftest_main(void)
{
	fpu_init_rc = ax_cpu_fpu_init();            /* the real CPU init, not test scaffolding */
	int rc = ax_sched_selftest();
	outb_(0xf4, rc ? 0x11 : 0x10);               /* isa-debug-exit; absent device: fall through */
	for (;;) __asm__ volatile("cli; hlt");
}
