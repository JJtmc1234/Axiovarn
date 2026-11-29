/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/log/klog.c - structured kernel log glue (T011, L14-W01). Design: docs/klog-design.md.
 * Owns: static ring, the one irq-safe lock, printk tee, console echo, reader wrapper, panic dump.
 * The ring itself (klog_core.c, W02) is lock-free; every call into it from here is under the
 * lock except klog_panic. Host-tested only unless a QEMU run is stated elsewhere. */
#include <ax/klog.h>
#include <ax/printk.h>
#if defined(AX_KLOG_PANIC_TEST) || defined(AX_KLOG_TS_TEST)
#include <ax/log.h>
#endif
#ifdef AX_KLOG_TS_TEST
#include <ax/refclk.h>   /* ax_refclk_ns, ax_clock_init, ax_tsc_source */
#endif
#ifndef KLOG_HOST
#include <ax/refclk.h>
/* Weak: arch/x86_64/tsc.c provides it, other arches do not (ts then stays 0). */
extern uint64_t ax_refclk_ns(void) __attribute__((weak));
static u64 boot_clock(void) { return ax_refclk_ns(); }   /* u64 and uint64_t differ in the kernel */
#endif

#ifndef KLOG_SLOTS
#define KLOG_SLOTS 256
#endif
#define KLOG_LINE_MAX 256
#define KLOG_PANIC_TAIL 16

static struct klog_record store[KLOG_SLOTS];
static struct klog_ring ring;
static int ready;
static int in_emit;                     /* set while klog itself writes to the console */
static int store_level = KLOG_DEBUG;
/* Default keeps today's behaviour: every ax_log line reaches the console. */
static int console_level = KLOG_DEBUG;
static u64 (*clock_ns)(void);
static ax_log_sink_t prev_sink;
static volatile char lock_flag;

static char tee_line[KLOG_MSG_MAX];
static unsigned tee_len;

#ifdef KLOG_HOST
static unsigned long irq_save(void) { return 0; }
static void irq_restore(unsigned long f) { (void)f; }
#else
static unsigned long irq_save(void)
{
	unsigned long f;

	__asm__ volatile("pushfq; popq %0; cli" : "=r"(f) : : "memory");
	return f;
}
static void irq_restore(unsigned long f)
{
	if (f & 0x200)
		__asm__ volatile("sti" : : : "memory");
}
#endif

/* Returns 1 with the lock held, 0 if it is busy (re-entry from an interrupt on this CPU,
 * or another CPU). Writers drop the record instead of spinning: logging never blocks. */
static int lock_try(unsigned long *fl)
{
	*fl = irq_save();
	if (__atomic_test_and_set(&lock_flag, __ATOMIC_ACQUIRE)) {
		irq_restore(*fl);
		return 0;
	}
	return 1;
}

static void unlock(unsigned long fl)
{
	__atomic_clear(&lock_flag, __ATOMIC_RELEASE);
	irq_restore(fl);
}

static u64 now(void)
{
	return clock_ns ? clock_ns() : 0;
}

static void emit(const char *s)
{
	ax_log_sink_t out;

	if (!ax_log_get_sink)
		return;
	out = ax_log_get_sink();
	while (*s)
		out(*s++);
}

static void tee_sink(char c)
{
	unsigned long fl;

	prev_sink(c);
	if (in_emit || !ready)
		return;
	/* The accumulator is shared state: take the lock (irqs off) so an interrupt that logs
	 * mid-line cannot splice into it. Busy lock: drop this char, never spin. */
	if (!lock_try(&fl))
		return;
	if (c == '\n') {
		tee_line[tee_len] = 0;
		if (tee_len && store_level >= KLOG_INFO)
			klog_ring_push(&ring, now(), 0, KLOG_INFO, "printk", tee_line);
		tee_len = 0;
	} else if (c != '\r' && tee_len < sizeof tee_line - 1) {
		tee_line[tee_len++] = c;
	}
	unlock(fl);
}

#ifdef AX_KLOG_TS_TEST
static u64 ts_test_clock(void)
{
	return (u64)ax_refclk_ns();
}
#endif

void klog_init(void)
{
	if (ready || !ax_log_get_sink)
		return;   /* no sink getter yet (printk.c not updated): stay inert */
	klog_ring_init(&ring, store, KLOG_SLOTS);
	prev_sink = ax_log_get_sink();
	ax_log_set_sink(tee_sink);
#ifndef KLOG_HOST
	if (ax_refclk_ns)
		clock_ns = boot_clock;   /* synthetic counter until ax_clock_init, TSC ns after */
#endif
#ifdef AX_KLOG_TS_TEST
	klog_set_clock(ts_test_clock);   /* TEST ONLY, default OFF */
#endif
	ready = 1;
}

int klog_ready(void)
{
	return ready;
}

void klog_set_clock(u64 (*now_ns)(void))
{
	clock_ns = now_ns;
}

void klog_set_store_level(int lvl) { store_level = lvl; }
void klog_set_console_level(int lvl) { console_level = lvl; }

static const char *const upper[] = { "ERR", "WARN", "INFO", "DEBUG" };

void klog_vwrite(int lvl, const char *sub, const char *fmt, va_list ap)
{
	char msg[KLOG_LINE_MAX];
	unsigned long fl;
	int saved_emit;

	if (lvl < KLOG_ERR || lvl > KLOG_DEBUG)
		lvl = KLOG_ERR;
	ax_vsnprintk(msg, sizeof msg, fmt, ap);
	if (ready && lvl <= store_level && lock_try(&fl)) {
		klog_ring_push(&ring, now(), 0, (u8)lvl, sub, msg);
		unlock(fl);
	}
	if (lvl <= console_level) {
		saved_emit = in_emit;
		in_emit = 1;
		emit("[");
		emit(upper[lvl]);
		emit("] ");
		emit(msg);
		emit("\n");
		in_emit = saved_emit;
	}
}

void klog_write(int lvl, const char *sub, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	klog_vwrite(lvl, sub, fmt, ap);
	va_end(ap);
}

u64 klog_dropped(void) { return ring.dropped; }
u64 klog_first_seq(void) { return klog_ring_first_seq(&ring); }
u64 klog_next_seq(void) { return klog_ring_next_seq(&ring); }

static int format_text(const struct klog_record *r, char *buf, usize n)
{
	u64 s = r->ts_ns / 1000000000ull, us = (r->ts_ns / 1000) % 1000000ull;
	int len = ax_snprintk(buf, n, "[%5llu.%06llu] %s %s\n", s, us,
			      klog_level_name(r->level), r->msg);

	if (len < 0 || (usize)len >= n)
		return -1;
	return len;
}

int klog_read(u64 *cursor, char *buf, usize n, int fmt)
{
	struct klog_record rec;
	unsigned long fl;
	int rc, len;

	if (!ready || !cursor || !buf || !n)
		return -1;
	if (!lock_try(&fl))
		return 0;
	rc = klog_ring_read(&ring, *cursor, &rec);
	if (rc == KLOG_E_OVERWRITTEN) {
		*cursor = klog_ring_first_seq(&ring);
		rc = klog_ring_read(&ring, *cursor, &rec);
	}
	unlock(fl);
	if (rc != KLOG_OK)
		return 0;
	len = fmt == KLOG_TEXT ? format_text(&rec, buf, n) : klog_format_json(&rec, buf, n);
	if (len > 0)
		(*cursor)++;
	return len;
}

void klog_panic(const char *fmt, va_list ap)
{
	char msg[KLOG_LINE_MAX], line[KLOG_LINE_MAX + 48];
	unsigned long fl;
	int have = lock_try(&fl);   /* best effort; proceed without it, never spin */
	u64 first, next, seq;
	int saved_emit;

	if (!ready)
		return;
	ax_vsnprintk(msg, sizeof msg, fmt, ap);
	klog_ring_push(&ring, now(), 0, KLOG_PANIC, "panic", msg);
	first = klog_ring_first_seq(&ring);
	next = klog_ring_next_seq(&ring);
	seq = next - first > KLOG_PANIC_TAIL ? next - KLOG_PANIC_TAIL : first;
	saved_emit = in_emit;
	in_emit = 1;
	emit("klog tail:\n");
	for (; seq < next; seq++) {
		struct klog_record rec;

		if (klog_ring_read(&ring, seq, &rec) != KLOG_OK)
			continue;
		if (format_text(&rec, line, sizeof line) > 0)
			emit(line);
	}
#ifdef AX_KLOG_PANIC_TEST
	/* TEST ONLY, default OFF (T011 follow-up, L14-W04): repeat the same bounded tail as JSONL so a
	 * QEMU test can check panic-level records. Production panic prints the text tail only. */
	seq = next - first > KLOG_PANIC_TAIL ? next - KLOG_PANIC_TAIL : first;
	for (; seq < next; seq++) {
		struct klog_record rec;

		if (klog_ring_read(&ring, seq, &rec) != KLOG_OK)
			continue;
		if (klog_format_json(&rec, line, sizeof line) > 0)
			emit(line);
	}
#endif
	in_emit = saved_emit;
	if (have)
		unlock(fl);
}

#ifdef CONFIG_KLOG_DEBUG
/* Debug aid (default off): print the whole ring as JSONL to the console. Call before
 * bootcheck_finish. Lines start with '{', never with a test marker. */
void klog_dump_json(void)
{
	char line[KLOG_LINE_MAX + 128];
	u64 c = klog_first_seq();
	int saved_emit;

#ifdef AX_KLOG_TS_TEST
	/* TEST ONLY, default OFF: calibrate the reference clock (it is not called by the default
	 * boot) and log across the boundary; ts must stay non-decreasing and become non-zero. */
	{
		int rc = ax_clock_init();

		klog_write(KLOG_INFO, "ts", "ax_clock_init rc=%d src=%s", rc, ax_tsc_source());
		klog_write(KLOG_INFO, "ts", "after clock init a");
		klog_write(KLOG_INFO, "ts", "after clock init b");
	}
#endif
	saved_emit = in_emit;
	in_emit = 1;
	while (klog_read(&c, line, sizeof line, KLOG_JSON) > 0)
		emit(line);
	in_emit = saved_emit;
#ifdef AX_KLOG_PANIC_TEST
	/* TEST ONLY, default OFF, never in a default build: deliberate panic after the dump. */
	ax_panic("klog panic test trigger");
#endif
}
#endif

#ifdef KLOG_HOST
/* Host test hook: force the lock busy/free to exercise the drop path. */
void klog_host_set_lock_busy(int busy)
{
	if (busy)
		__atomic_test_and_set(&lock_flag, __ATOMIC_ACQUIRE);
	else
		__atomic_clear(&lock_flag, __ATOMIC_RELEASE);
}
#endif
