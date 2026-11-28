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

/* T005 (MMIO mapper) does not exist yet. Only the xAPIC path calls it; x2APIC does not.
 * Weak so the real one wins when it lands. */
__attribute__((weak)) void *ax_mmio_map(uint64_t phys, size_t len) { (void)phys; (void)len; return 0; }

#define WD_TICKS 1500                   /* 15 s at 100 Hz; the whole suite needs about 4 s */
#define MAX_T 16
#define STK 16384
static struct ax_thread tpool[MAX_T];
static unsigned char spool[MAX_T][STK] __attribute__((aligned(16)));
static int tused;

static struct ax_thread *spawn(const char *name, void (*fn)(void *), void *arg)
{
	if (tused >= MAX_T) return 0;
	int i = tused++;
	return ax_thread_create_static(&tpool[i], spool[i], STK, name, fn, arg);
}

static inline void outb_(uint16_t p, uint8_t v) { __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(p)); }
static void exit_qemu(int fail)
{
	outb_(0xf4, fail ? 0x11 : 0x10);
	for (;;) __asm__ volatile("cli; hlt");
}

static int pass, fail;
static void result(const char *name, int ok)
{
	printk("AXV-TEST %s preempt.%s\n", ok ? "PASS" : "FAIL", name);
	if (ok) pass++; else fail++;
}

/* Watchdog: runs from the tick ISR (IF=0). Independent of the preempt hook, so it can
 * fail a run where preemption does not work. Chains to ax_sched_tick unless NOHOOK. */
static volatile uint64_t wd_ticks;
static struct ax_regs *wd_hook(struct ax_regs *f)
{
	if (++wd_ticks > WD_TICKS) {
		printk("AXV-TEST FAIL preempt.watchdog (no preemption after %d ticks)\n", WD_TICKS);
		printk("AXV-TEST END preempt pass=%d fail=%d skip=0\n", pass, fail + 1);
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
	printk("AXV-TEST END preempt pass=%d fail=%d skip=0\n", pass, fail);
	return fail != 0;
}

void __wrap_kmain(void)
{
	serial_init();
	printk("Axiovarn kernel booted (preempt selftest build)\n");
	exit_qemu(selftest());
}
#endif
