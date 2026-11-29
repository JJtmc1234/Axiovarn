/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/klog.h - structured kernel log glue (T011, L14-W01). See docs/klog-design.md.
 * Sits on klog_core (ring + JSON formatter, W02). No allocation; static ring. */
#ifndef AX_KLOG_H
#define AX_KLOG_H

#include <stdarg.h>
#include <ax/types.h>
#include <ax/klog_core.h>
#include <ax/printk.h>

/* Returns the currently installed printk sink (the default serial sink counts). Added to
 * printk.c/printk.h by the hooks branch (agent/L14-W01-hooks, pending L06); redeclared here
 * as weak so this unit links (and stays inert: klog_init is a no-op) before that merge. */
ax_log_sink_t ax_log_get_sink(void) __attribute__((weak));

#define KLOG_JSON 0
#define KLOG_TEXT 1

/* snprintf-like formatter for the printk subset: %[flags # 0 -][width][l|ll|z]conv with conv
 * d i u x X o c s p %. '#' gives 0x/0X (non-zero x/X) or a leading 0 (o). Unknown specs are
 * printed literally and consume no argument. Rules: kernel/log/klog_fmt.c.
 * Always NUL terminates when n > 0. Returns the length the full output needs. */
int ax_vsnprintk(char *buf, usize n, const char *fmt, va_list ap);
int ax_snprintk(char *buf, usize n, const char *fmt, ...) AX_PRINTF(3, 4);

/* Install the ring and the printk tee. Needs no allocator. Call right after serial_init. */
void klog_init(void);
/* Nonzero once klog_init has run (ax_log falls back to the plain sink before that). */
int klog_ready(void);
/* Register a monotonic nanosecond clock. x86_64 default: ax_refclk_ns (set in klog_init), an ordering
 * stamp that is synthetic until ax_clock_init and not wall time. Other arches: ts stays 0 until set.
 * See docs/klog-clock-wiring.md. */
void klog_set_clock(u64 (*now_ns)(void));

/* Store a record and echo "[LEVEL] msg\n" to the console if lvl <= console level. */
void klog_vwrite(int lvl, const char *sub, const char *fmt, va_list ap);
void klog_write(int lvl, const char *sub, const char *fmt, ...) AX_PRINTF(3, 4);

/* Level filters apply to ax_log levels 0..3 only (higher number = less severe). KLOG_PANIC (4)
 * is the most severe despite its number: klog_panic ignores both thresholds. */
void klog_set_store_level(int lvl);
void klog_set_console_level(int lvl);
u64  klog_dropped(void);
u64  klog_first_seq(void);
u64  klog_next_seq(void);

/* Read the record at *cursor as one whole line (KLOG_JSON or KLOG_TEXT).
 * Returns bytes written, 0 if no record yet, -1 if buf is too small (cursor kept).
 * A cursor older than the oldest record jumps to the oldest. Advances *cursor. */
int klog_read(u64 *cursor, char *buf, usize n, int fmt);

/* Panic path: record the panic message (no echo), then print the last records as text
 * to the current sink. Bounded, lock-free, no allocation, never calls ax_panic. */
void klog_panic(const char *fmt, va_list ap);

#ifdef CONFIG_KLOG_DEBUG
void klog_dump_json(void);   /* debug only: whole ring as JSONL to the console */
#endif

#endif
