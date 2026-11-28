/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/klog_core.h - structured kernel log core: record, ring buffer, JSONL formatter.
 * Schema v1: see docs/klog-design.md (W01).
 *
 * CONCURRENCY: NO locking, no atomics. Callers MUST serialize every call that
 * touches a ring (push, get, read, init) against each other, e.g. with an
 * irq-save spinlock in the klog.c wrapper. Matters once SMP and T008 exist.
 * A panic dump must not take that lock. Freestanding, no allocation. */
#ifndef AX_KLOG_CORE_H
#define AX_KLOG_CORE_H

#include <ax/types.h>

#define KLOG_SUBSYS_MAX 16
#define KLOG_MSG_MAX    128

/* Levels 0..3 match AX_LOG_*; PANIC is emitted only by ax_panic.
 * WARNING: lower number = more severe for 0..3, but KLOG_PANIC (4) is the MOST
 * severe level even though it is numerically above KLOG_DEBUG. A plain
 * `lvl <= threshold` filter would hide panic records at every threshold, so
 * level filters (store/console/dmesg) must special-case KLOG_PANIC (always
 * pass) or map levels through a severity-rank helper. The core itself never
 * compares levels. */
enum { KLOG_ERR = 0, KLOG_WARN = 1, KLOG_INFO = 2, KLOG_DEBUG = 3, KLOG_PANIC = 4 };

#define KLOG_F_TRUNC 0x01 /* msg was cut to KLOG_MSG_MAX - 1 bytes */

struct klog_record {
	u64 seq;
	u64 ts_ns;
	u16 cpu;
	u8  level;
	u8  flags;                    /* KLOG_F_* */
	char subsys[KLOG_SUBSYS_MAX]; /* NUL-terminated, truncated */
	char msg[KLOG_MSG_MAX];       /* NUL-terminated, truncated */
};

struct klog_ring {
	struct klog_record *recs; /* caller-provided storage */
	u32 cap;                  /* number of slots */
	u32 head;                 /* next slot to write */
	u32 count;                /* valid records, <= cap */
	u64 next_seq;             /* seq of next record, starts at 1 */
	u64 dropped;              /* records overwritten */
};

void klog_ring_init(struct klog_ring *r, struct klog_record *storage, u32 cap);
/* Append; overwrites oldest when full. Returns the seq assigned (0 if cap == 0). */
u64 klog_ring_push(struct klog_ring *r, u64 ts_ns, u16 cpu, u8 level,
		   const char *subsys, const char *msg);
/* Read the i-th oldest valid record (0 = oldest). NULL if out of range. */
const struct klog_record *klog_ring_get(const struct klog_ring *r, u32 i);
/* Index of the first valid record with seq >= want; r->count if none. */
u32 klog_ring_find_seq(const struct klog_ring *r, u64 want);

/* Seq-addressed API for readers (dmesg). first = oldest seq still held (== next
 * when empty); next = seq the next push will get. */
u64 klog_ring_first_seq(const struct klog_ring *r);
u64 klog_ring_next_seq(const struct klog_ring *r);
enum { KLOG_OK = 0, KLOG_E_NOTYET = -1, KLOG_E_OVERWRITTEN = -2 };
/* Copy record `seq` into *out. KLOG_E_NOTYET if seq >= next; KLOG_E_OVERWRITTEN
 * if seq < first (caller resyncs to first_seq; dropped = first - seq). Never blocks.
 * No internal locking: the caller serializes against klog_ring_push. */
int klog_ring_read(const struct klog_ring *r, u64 seq, struct klog_record *out);

const char *klog_level_name(u8 level);

/* Format one record as a JSON object plus '\n' into buf. Always NUL-terminates
 * when size > 0. Returns bytes written excluding NUL, or -1 if it did not fit
 * (buf then holds nothing usable). */
int klog_format_json(const struct klog_record *rec, char *buf, usize size);

#endif
