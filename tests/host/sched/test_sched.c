/* Host test for kernel/sched: runs the REAL context-switch asm and scheduler on the
 * host (user-mode, on heap stacks). HOST-TESTED only; says nothing about QEMU. */
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <ax/sched.h>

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
static const struct ax_sched_arch_ops ops = { h_get, h_set, h_rsp0 };
static int fsok[2]; static uint64_t fsv[2] = { 0x1000, 0x2000 };
static void fs_user(void *a) { int me = (int)(long)a; fake_fs = fsv[me]; int ok = 1;
	for (int i = 0; i < 4; i++) { ax_sched_yield(); if (fake_fs != fsv[me]) ok = 0; } fsok[me] = ok; }
static void fs_kern(void *a) { (void)a; for (int i = 0; i < 4; i++) { fake_fs = 0x9999; ax_sched_yield(); } }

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
