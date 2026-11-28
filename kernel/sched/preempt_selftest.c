/* SPDX-License-Identifier: GPL-3.0-only */
/* QEMU self-test for timer preemption, sleep and wait queues. L05-W09.
 * Built only with CFLAGS=-DAX_PREEMPT_SELFTEST LDFLAGS=--wrap=kmain (tests/qemu/preempt.sh);
 * otherwise this file is empty. __wrap_kmain replaces L06's kmain, main.c is untouched.
 *
 * Bring-up is the minimum the LAPIC timer needs, NOT arch_init (which does not boot
 * clean yet: ACPI parser faults). Same route L04's docs/T006.md verified: GDT, IDT,
 * exceptions, PIC off, LAPIC (x2APIC, needs KVM -cpu host), IRQ table, then the
 * scheduler, the timer and the preempt hook.
 *
 * Proof of preemption: SPIN never yields and never blocks. COUNT can only run if the
 * tick switched SPIN out. Negative control (-DAX_PREEMPT_NOHOOK): the preempt hook is not
 * installed, a watchdog hook only counts ticks and fails the run after WD_TICKS.
 * Exit: isa-debug-exit 0x10 = pass (QEMU rc 33), 0x11 = fail (rc 35).
 * Threads never printk (serial is not reentrant); results are printed from idle context
 * once every thread has exited. */
#ifdef AX_PREEMPT_SELFTEST
#include <stdint.h>
#include <stdbool.h>
#include <ax/sched.h>
#include <ax/preempt.h>
#include <ax/time.h>
#include <ax/cpu.h>
#include <ax/printk.h>
#include <ax/serial.h>

void ax_gdt_init(void);
void ax_idt_init(void);
void ax_exceptions_init(void);
void ax_pic_disable(void);
void ax_lapic_init(uint64_t hhdm_offset);
void ax_irq_init(void);
bool lapic_is_x2apic(void);
#include <ax/irq.h>

/* T005 (MMIO mapper) does not exist yet. Only the xAPIC path calls it; x2APIC does not.
 * Weak so the real one wins when it lands. */
__attribute__((weak)) void *ax_mmio_map(uint64_t phys, size_t len) { (void)phys; (void)len; return 0; }

#define WD_TICKS 1500                   /* 15 s at 100 Hz; the whole suite needs about 4 s */
#define MAX_T 32
#define STK 16384
static struct ax_thread tpool[MAX_T];
static unsigned char spool[MAX_T][STK] __attribute__((aligned(16)));
static int tused;
static int pass, fail, skipped;          /* tentative definition: spawn() reports exhaustion */

static struct ax_thread *spawn(const char *name, void (*fn)(void *), void *arg)
{
	if (tused >= MAX_T) { printk("AXV-TEST FAIL preempt.thread-pool-exhausted (spawn %s)\n", name); fail++; return 0; }
	int i = tused++;
	return ax_thread_create_static(&tpool[i], spool[i], STK, name, fn, arg);
}

static inline void outb_(uint16_t p, uint8_t v) { __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(p)); }
static void exit_qemu(int fail)
{
	outb_(0xf4, fail ? 0x11 : 0x10);
	for (;;) __asm__ volatile("cli; hlt");
}

static int pass, fail, skipped;
static void result(const char *name, int ok)
{
	printk("AXV-TEST %s preempt.%s\n", ok ? "PASS" : "FAIL", name);
	if (ok) pass++; else fail++;
}
static void skip(const char *name, const char *why)
{
	printk("AXV-TEST SKIP preempt.%s (%s)\n", name, why);
	skipped++;
}

/* Watchdog: runs from the tick ISR (IF=0). Independent of the preempt hook, so it can
 * fail a run where preemption does not work. Chains to ax_sched_tick unless NOHOOK. */
static volatile uint64_t wd_ticks;
static struct ax_regs *wd_hook(struct ax_regs *f)
{
	if (++wd_ticks > WD_TICKS) {
		printk("AXV-TEST FAIL preempt.watchdog (no preemption after %d ticks)\n", WD_TICKS);
		printk("AXV-TEST END preempt pass=%d fail=%d skip=%d\n", pass, fail + 1, skipped);
		exit_qemu(1);
	}
#ifndef AX_PREEMPT_NOHOOK
	return ax_sched_tick(f);
#else
	return f;
#endif
}

/* --- test 1: a thread that never yields is switched out by the tick --- */
static volatile uint64_t spin_n;          /* SPIN's progress */
static volatile int stop_spin;
static volatile uint64_t spin_at_count_start, ticks_at_count_start, ticks_at_count_end;
static volatile uint64_t count_n, ns_at_count_start, ns_at_count_end;
static volatile uint64_t sw_at_start, sw_at_end;
static void spin(void *arg)
{
	(void)arg;
	while (!stop_spin) spin_n++;          /* never yields, never blocks */
}
static void counter(void *arg)
{
	(void)arg;
	spin_at_count_start = spin_n;
	ticks_at_count_start = ax_ticks();
	sw_at_start = ax_sched_switch_count();
	ns_at_count_start = ax_time_ns();
	/* Needs several slices: each COUNT/SPIN handoff costs a slice (10 ticks). */
	while (count_n < 5) {
		uint64_t before = ax_ticks();
		while (ax_ticks() < before + ax_sched_slice() + 1) { }   /* burn one slice, no yield */
		count_n++;
	}
	ticks_at_count_end = ax_ticks();
	sw_at_end = ax_sched_switch_count();
	ns_at_count_end = ax_time_ns();
	stop_spin = 1;
}

/* --- test 2: sleep wakes after the requested ticks, others run meanwhile --- */
static volatile uint64_t sl_t0, sl_t1, sl_ns0, sl_ns1;
static volatile int sleeper_done;
static void sleeper(void *arg)
{
	(void)arg;
	sl_t0 = ax_ticks(); sl_ns0 = ax_time_ns();
	ax_sleep_ticks(20);
	sl_t1 = ax_ticks(); sl_ns1 = ax_time_ns();
	sleeper_done = 1;
}

/* --- test 3: wait queue timeout, then wake_one from another thread --- */
static struct ax_waitq wq = AX_WAITQ_INIT;
static volatile int to_rc = 99, wk_rc = 99;
static volatile uint64_t to_t0, to_t1;
static volatile int waiter_ready, waiter_done;
static void waiter(void *arg)
{
	(void)arg;
	to_t0 = ax_ticks();
	to_rc = ax_waitq_wait(&wq, 10);                 /* nobody wakes: must time out */
	to_t1 = ax_ticks();
	waiter_ready = 1;
	wk_rc = ax_waitq_wait(&wq, AX_WAIT_FOREVER);    /* woken by waker */
	waiter_done = 1;
}
static void waker(void *arg)
{
	(void)arg;
	while (!waiter_ready) ax_sched_yield();
	while (ax_waitq_empty(&wq)) ax_sched_yield();   /* waiter has queued itself */
	ax_waitq_wake_one(&wq);
}

/* --- test 4: ax_preempt_disable() blocks involuntary switches, enable runs the pending one --- */
static volatile uint64_t q_n, q_before, q_during, q_after, sw_before, sw_during;
static volatile int stop_q, p_done;
static void qthread(void *arg) { (void)arg; while (!stop_q) q_n++; }
static void pthread(void *arg)
{
	(void)arg;
	ax_preempt_disable();
	q_before = q_n; sw_before = ax_sched_switch_count();
	uint64_t t0 = ax_ticks();
	while (ax_ticks() < t0 + 3 * ax_sched_slice() + 1) { }   /* 3+ slices with Q READY */
	q_during = q_n; sw_during = ax_sched_switch_count();
	ax_preempt_enable();                  /* pending tick must yield here: Q runs */
	q_after = q_n;
	stop_q = 1; p_done = 1;
}

/* --- test 3: slice length controls switch rate. Two CPU-bound threads, a controller sleeps 60 ticks --- */
static volatile int stop_c;
static volatile uint64_t c_sw, c_dt;
static void spin_c(void *arg) { (void)arg; while (!stop_c) { } }
static void ctl(void *arg)
{
	(void)arg;
	uint64_t s0 = ax_sched_switch_count(), t0 = ax_ticks();
	ax_sleep_ticks(60);
	c_sw = ax_sched_switch_count() - s0; c_dt = ax_ticks() - t0;
	stop_c = 1;
}
static int all_done(void)
{
	for (int i = 0; i < tused; i++) if (tpool[i].state != AX_THREAD_ZOMBIE) return 0;
	return 1;
}
static void drain_all(void) { while (!all_done()) ax_sched_yield(); ax_sched_yield(); }
static void slice_phase(uint32_t n, uint64_t *sw, uint64_t *dt)
{
	ax_sched_set_slice(n); stop_c = 0;
	spawn("spin_c1", spin_c, 0); spawn("spin_c2", spin_c, 0); spawn("ctl", ctl, 0);
	drain_all();
	*sw = c_sw; *dt = c_dt;
}

static void drain(void) { while (ax_sched_ready_count() || !(waiter_done && sleeper_done && stop_spin)) ax_sched_yield(); ax_sched_yield(); }

/* --- test 6: wakes from a NON-timer IRQ, interruption from an ISR, ms timeouts, hook negative ---
 * A self-IPI (x2APIC: one write of the vector to MSR 0x83F) is the second IRQ source. The waiters wait
 * FOREVER, so nothing but that IRQ's handler can end the wait (the tick cannot: no timeout). With
 * -DAX_PREEMPT_IRQ_NOPRODUCER the handler sets the state but never calls wake_one: the wait never ends and
 * the checks FAIL (negative control, QEMU rc 35). x2APIC only: xAPIC would need ax_mmio_map (not in tree). */

#ifdef AX_WAIT_BIND_SELFTEST
/* --- test 7: the axfs/wait.h binder (kernel/sched/wait_bind.c) --------------------------------------------------
 * Built only when L07's axfs/wait.h is in the tree (tests/qemu/preempt.sh adds -DAX_WAIT_BIND_SELFTEST then).
 * A channel waiter sleeps FOREVER in ax_wait_until; only the self-IPI handler's ax_wake can end it. */
#include <ax/syscall.h>          /* AX_EINTR */
#include <axfs/wait.h>
uint64_t ax_tty_now_ms(void);
static volatile int bind_flag, bind_rc = 99, bind_done, bind_irq_runs;
static volatile int bind_i_rc = 99, bind_i_done;
static struct ax_thread *bind_i_target;
static int bind_chan_a, bind_chan_b;
static int bind_cond(void *arg) { (void)arg; return bind_flag; }
static void bind_thread(void *arg) { (void)arg; bind_rc = ax_wait_until(&bind_chan_a, bind_cond, 0); bind_done = 1; }
static void bind_i_thread(void *arg) { (void)arg; bind_i_rc = ax_wait_until(&bind_chan_b, bind_cond, 0); bind_i_done = 1; }
#endif

static struct ax_waitq wq2 = AX_WAITQ_INIT;
static volatile int irq_mode, irq_runs, irq_flag, irq_queued, irq_cur_is_target, irq_r1, irq_r2;
static struct ax_thread *irq_target, *irq_t2;
static volatile int a_rc = 99, a_done, i_rc = 99, i_done, b_rc = 99, b_done;
static int cond_irq(void *arg) { (void)arg; return irq_flag; }
static void irq_handler(struct ax_regs *r, void *arg)
{
	(void)r; (void)arg;
	irq_runs++;
	irq_queued = !ax_waitq_empty(&wq2);
	irq_cur_is_target = (ax_sched_current() == irq_target);
	if (irq_mode == 1) {
		irq_flag = 1;                                 /* state first ... */
#ifndef AX_PREEMPT_IRQ_NOPRODUCER
		irq_r1 = ax_waitq_wake_one(&wq2);             /* ... then the wake */
#endif
#ifdef AX_WAIT_BIND_SELFTEST
	} else if (irq_mode == 4) {
		bind_irq_runs++;
		bind_flag = 1;                                /* state first ... */
#ifndef AX_PREEMPT_IRQ_NOPRODUCER
		ax_wake(&bind_chan_a);                        /* ... then the binder's wake (wake_all of the slot) */
#endif
	} else if (irq_mode == 5) {
		bind_irq_runs++;
		bind_i_target->sig_pending = 1;               /* signal layer: pending bit ... */
		irq_r1 = ax_waitq_interrupt(bind_i_target, 0);/* ... then the wake: -AX_EINTR, not -AX_ERESTARTSYS */
#endif
	} else if (irq_mode == 3) {
		irq_r1 = ax_waitq_interrupt(irq_target, 0);   /* first waiter: interrupted, unlinked ... */
		irq_r2 = ax_waitq_wake_one(&wq2);             /* ... so this wake reaches the second one */
	}
}
static void a_thread(void *arg) { (void)arg; a_rc = ax_waitq_wait_cond(&wq2, cond_irq, 0, AX_WAIT_FOREVER); a_done = 1; }
static void i_thread(void *arg) { (void)arg; i_rc = ax_waitq_wait_ex(&wq2, AX_WAIT_FOREVER, AX_WAITF_INTR, 0); i_done = 1; }
static void b_thread(void *arg) { (void)arg; b_rc = ax_waitq_wait(&wq2, AX_WAIT_FOREVER); b_done = 1; }

static int blocked_within(struct ax_thread *t, uint64_t ticks)
{
	uint64_t end = ax_ticks() + ticks;
	while (t->state != AX_THREAD_BLOCKED && ax_ticks() < end) ax_sched_yield();
	return t->state == AX_THREAD_BLOCKED;
}
static int done_within(volatile int *d, uint64_t ticks)
{
	uint64_t end = ax_ticks() + ticks;
	while (!*d && ax_ticks() < end) ax_sched_yield();
	return *d;
}
static void send_ipi(int vec) { ax_wrmsr(0x83F, (uint64_t)vec); }

static volatile uint64_t ms_t0, ms_t1; static volatile int ms_rc = 99, ms_done;
static int cond_never(void *arg) { (void)arg; return 0; }
static void ms_thread(void *arg)
{
	(void)arg;
	ms_t0 = ax_now_ms();
	ms_rc = ax_waitq_wait_cond_ms(&wq2, cond_never, 0, 55);
	ms_t1 = ax_now_ms();
	ms_done = 1;
}

static volatile int hook_calls;
static struct ax_regs *count_hook(struct ax_regs *f) { hook_calls++; return f; }
static volatile int hk_done;
static void hk_thread(void *arg)
{
	(void)arg;
	ax_sched_current()->sig_pending = 1;           /* pending signal, but every tick here interrupts ring 0 */
	uint64_t end = ax_ticks() + 15;
	while (ax_ticks() < end) { }
	ax_sched_current()->sig_pending = 0;
	hk_done = 1;
}


#ifdef AX_WAIT_BIND_SELFTEST
static volatile uint64_t bm_t0, bm_t1; static volatile int bm_rc = 99, bm_done;
static void bind_ms_thread(void *arg)
{
	(void)arg;
	bm_t0 = ax_tty_now_ms();
	bm_rc = ax_wait_until_ms(&bind_chan_a, cond_never, 0, 55);    /* VTIME style: nobody wakes it */
	bm_t1 = ax_tty_now_ms();
	bm_done = 1;
}
#endif

static void irq_phase(void)
{
	int x2 = lapic_is_x2apic();
	int vec = x2 ? ax_irq_alloc_vector() : -1;
	if (!x2 || vec < 0 || ax_irq_register((uint8_t)vec, irq_handler, 0) != 0) {
		skip("irq-wake", x2 ? "no vector" : "xAPIC mode: self-IPI needs ax_mmio_map");
	} else {
		/* A: cond waiter, FOREVER, woken only by the IRQ handler */
		irq_mode = 1;
		int runs_start = irq_runs;
		irq_target = spawn("irqA", a_thread, 0);
		int blocked = blocked_within(irq_target, 100);
		int ran0 = irq_runs;
		if (blocked) send_ipi(vec);
		int ended = done_within(&a_done, 100);
		result("irq-cond-waiter-was-blocked-before-ipi", blocked && ran0 == runs_start);
		result("irq-handler-ran-once", irq_runs == ran0 + 1);
		result("irq-handler-saw-waiter-queued", irq_queued == 1);
		result("irq-handler-not-on-waiter-thread", irq_cur_is_target == 0);
		result("irq-cond-wake-rc", ended && a_rc == 1);
		result("irq-wake-one-returned-1", irq_r1 == 1);

		/* B: interrupt the first (INTR) waiter from the ISR, the wake_one in the same ISR must reach the second */
		irq_mode = 3; irq_r1 = irq_r2 = 0;
		irq_target = spawn("irqI", i_thread, 0);
		int b1 = blocked_within(irq_target, 100);
		struct ax_thread *tb = spawn("irqB", b_thread, 0);
		int b2 = blocked_within(tb, 100);
		if (b1 && b2) send_ipi(vec);
		int e1 = done_within(&i_done, 100), e2 = done_within(&b_done, 100);
		result("irq-two-waiters-blocked", b1 && b2);
		result("irq-interrupt-from-isr", e1 && i_rc == -AX_ERESTARTSYS && irq_r1 == 1);
		result("irq-wake-after-interrupt-reaches-second", e2 && b_rc == 0 && irq_r2 == 1);
		result("irq-queue-empty-after", ax_waitq_empty(&wq2));
		(void)irq_t2;

#ifdef AX_WAIT_BIND_SELFTEST
		/* C: ax_wait_until on a channel, woken by ax_wake from a NON-timer IRQ */
		irq_mode = 4; int br0 = bind_irq_runs;
		struct ax_thread *bt = spawn("bind", bind_thread, 0);
		int bb = blocked_within(bt, 100);
		int bran = bind_irq_runs;                     /* sampled while it is blocked, BEFORE the IPI */
		if (bb) send_ipi(vec);
		int be = done_within(&bind_done, 100);
		result("bind-waiter-blocked-before-ipi", bb && bran == br0);
		result("bind-wait-until-woken-by-ax-wake-from-irq", be && bind_rc == 0 && bind_flag == 1 && bind_irq_runs == br0 + 1);

		/* D: ax_wait_until interrupted from the ISR: -AX_EINTR (the kernel-internal 512 must not leak) */
		irq_mode = 5; irq_r1 = 0; bind_flag = 0;
		bind_i_target = spawn("bindI", bind_i_thread, 0);
		int bi = blocked_within(bind_i_target, 100);
		if (bi) send_ipi(vec);
		int bie = done_within(&bind_i_done, 100);
		result("bind-intr-from-isr-rc-eintr", bi && bie && bind_i_rc == -AX_EINTR && irq_r1 == 1);
		result("bind-intr-rc-not-erestartsys", bind_i_rc != -AX_ERESTARTSYS);
#endif
	}

	/* ms timeout is a lower bound against the independent ax_now_ms() */
	spawn("ms", ms_thread, 0);
	int ms_ok = done_within(&ms_done, 200);
	result("until-ms-timeout-rc-0", ms_ok && ms_rc == 0);
	result("until-ms-lower-bound", ms_ok && ms_t1 - ms_t0 >= 55);
	result("until-ms-upper-bound", ms_ok && ms_t1 - ms_t0 <= 55 + 5 * 10 * ax_sched_slice());
	printk("preempt: until_ms 55 took %u ms\n", (unsigned)(ms_t1 - ms_t0));

#ifdef AX_WAIT_BIND_SELFTEST
	spawn("bindms", bind_ms_thread, 0);
	int bm_ok = done_within(&bm_done, 200);
	result("bind-wait-until-ms-timeout-rc-0", bm_ok && bm_rc == 0);
	result("bind-wait-until-ms-lower-bound", bm_ok && bm_t1 - bm_t0 >= 55);
	result("bind-wait-until-ms-upper-bound", bm_ok && bm_t1 - bm_t0 <= 55 + 5 * 10 * ax_sched_slice());
	printk("preempt: bind wait_until_ms 55 took %u ms\n", (unsigned)(bm_t1 - bm_t0));
#else
	skip("bind", "axfs/wait.h not in the tree, wait_bind.c not built: NOT QEMU-TESTED");
#endif

	/* user-return hook: a ring-0 tick with sig_pending set must NOT call it (the positive ring-3 path is a separate boot: tests/qemu/preempt-user.sh) */
	hook_calls = 0;
	ax_sched_set_user_return_hook(count_hook);
	spawn("hk", hk_thread, 0);
	int hk_ok = done_within(&hk_done, 100);
	ax_sched_set_user_return_hook(0);
	result("hook-not-called-for-ring0-tick", hk_ok && hook_calls == 0);
	skip("user-return-hook-ring3", "needs a ring-3 frame: QEMU-TESTED separately by tests/qemu/preempt-user.sh (in-place edit contract only), not in this boot");
}

static int selftest(void)
{
	printk("AXV-TEST BEGIN preempt\n");
	ax_gdt_init(); ax_idt_init(); ax_exceptions_init();
	ax_pic_disable();
	ax_lapic_init(0);
	ax_irq_init();
	ax_sched_init();
	ax_timer_init();
	printk("preempt: timer hz=%u\n", (unsigned)ax_timer_hz());
	ax_preempt_init();                    /* installs ax_sched_tick ... */
	ax_timer_set_tick_hook(wd_hook);      /* ... then the watchdog wraps it */
	ax_sti();

	uint64_t t_boot = ax_ticks();
	spawn("spin", spin, 0);
	spawn("count", counter, 0);
	spawn("sleeper", sleeper, 0);
	spawn("waiter", waiter, 0);
	spawn("waker", waker, 0);
	drain();
	(void)t_boot;

	uint64_t sw5, dt5, sw20, dt20;
	ax_sched_set_slice(AX_SCHED_SLICE_TICKS);
	spawn("q", qthread, 0); spawn("p", pthread, 0);
	drain_all();
	slice_phase(5, &sw5, &dt5);
	slice_phase(20, &sw20, &dt20);
	ax_sched_set_slice(AX_SCHED_SLICE_TICKS);

	irq_phase();

	result("tick-advances", ax_ticks() > 0);
	result("never-yielding-thread-ran", spin_n > 0 && spin_at_count_start > 0);
	result("counter-ran-only-via-preemption", count_n == 5);
	result("switches-from-ticks", sw_at_end - sw_at_start >= 5);
	result("time-elapsed-plausible", ticks_at_count_end > ticks_at_count_start + 5 * ax_sched_slice());
	/* Sleep and timeout are LOWER bounds. After expiry the thread is READY behind the
	 * CPU-bound threads (spin, count), each burning a whole slice, so the upper bound is
	 * timeout + a few slices. Measured values are printed below. */
	uint64_t slack = 5 * ax_sched_slice();
	{   /* tick count (LAPIC) against the TSC clock: two independent sources must agree */
		uint64_t dt = ticks_at_count_end - ticks_at_count_start, dns = ns_at_count_end - ns_at_count_start;
		uint64_t exp_ns = dt * 1000000000ULL / ax_timer_hz();
		result("ticks-match-clock", dt > 0 && dns > exp_ns * 3 / 4 && dns < exp_ns * 5 / 4);
		printk("preempt: counter span dt=%u ticks dns=%u exp_ns=%u\n", (unsigned)dt, (unsigned)dns, (unsigned)exp_ns);
	}
	result("sleep-20-ticks", sl_t1 - sl_t0 >= 20 && sl_t1 - sl_t0 <= 20 + slack);
	result("sleep-ns-plausible", sl_ns1 - sl_ns0 >= 190000000ULL && sl_ns1 - sl_ns0 <= 1000000000ULL);
	result("waitq-timeout-rc", to_rc == -1);
	result("waitq-timeout-ticks", to_t1 - to_t0 >= 10 && to_t1 - to_t0 <= 10 + slack);
	result("waitq-wake-one-rc", wk_rc == 0);
	result("disable-blocks-involuntary-switch", q_before > 0 && q_during == q_before && sw_during == sw_before);
	result("enable-runs-pending-yield", p_done && q_after > q_before);
	printk("preempt: disable: q %u -> %u -> %u, switches %u -> %u\n", (unsigned)q_before, (unsigned)q_during,
	       (unsigned)q_after, (unsigned)sw_before, (unsigned)sw_during);
	result("slice5-switch-rate", sw5 >= dt5 / 5 / 2 && sw5 <= dt5 / 5 * 2 + 4);
	result("slice20-switch-rate", sw20 >= 1 && sw20 <= dt20 / 20 * 2 + 4);
	result("shorter-slice-more-switches", sw5 > sw20);
	printk("preempt: slice5 sw=%u dt=%u, slice20 sw=%u dt=%u\n", (unsigned)sw5, (unsigned)dt5, (unsigned)sw20, (unsigned)dt20);
	printk("preempt: sleep dt=%u ticks, waitq timeout dt=%u ticks\n", (unsigned)(sl_t1 - sl_t0), (unsigned)(to_t1 - to_t0));
	printk("preempt: spin_n=%u count_n=%u ticks=%u switches=%u\n", (unsigned)spin_n, (unsigned)count_n,
	       (unsigned)ax_ticks(), (unsigned)ax_sched_switch_count());
	printk("AXV-TEST END preempt pass=%d fail=%d skip=%d\n", pass, fail, skipped);
	return fail != 0;
}

void __wrap_kmain(void)
{
	serial_init();
	printk("Axiovarn kernel booted (preempt selftest build)\n");
	exit_qemu(selftest());
}
#endif
