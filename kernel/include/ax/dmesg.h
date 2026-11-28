/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/dmesg.h - read API over the kernel log ring (T011, L14-W03).
 * Built on L14-W02's ax/klog_core.h (ring pointer passed in, no global, no locking).
 * Record layout and JSONL schema are PROVISIONAL pending L14-W01's docs/klog-design.md. */
#ifndef AX_DMESG_H
#define AX_DMESG_H

#include <ax/types.h>
#include <ax/klog_core.h>

/* LEVEL ORDERING TRAP: KLOG_PANIC is 4, numerically ABOVE KLOG_DEBUG (3), but it is the MOST
 * severe level. A filter written as "level <= max_level" would hide panic records. Never
 * compare klog levels numerically without special-casing KLOG_PANIC (see ax_dmesg_read). */
enum { AX_DMESG_PLAIN = 0, AX_DMESG_JSONL = 1 };

/* Per-reader cursor. Reading never consumes records, so readers don't disturb each other. */
struct ax_dmesg_cursor {
	u64 next_seq;	/* next record sequence number to deliver */
	u64 dropped;	/* records lost to ring overwrite since open (this reader only) */
};

/* Start reading at since_seq. 0, or a seq older than the oldest record still held, starts
 * at the oldest record (this is not counted as dropped). A seq beyond the newest waits for
 * that record to appear. */
void ax_dmesg_open(struct ax_dmesg_cursor *c, const struct klog_ring *r, u64 since_seq);

/* Format the next record with level <= max_level (KLOG_ERR most severe) as one complete
 * line ending in '\n' (NUL-terminated too; the NUL is not counted). Records above
 * max_level are skipped.
 * Returns bytes written (> 0); 0 if no new matching record (cursor kept so a later call
 * sees new records); -AX_EINVAL for bad args; -AX_ERANGE if cap cannot hold the line
 * (cursor not advanced, buf[0] = 0, never a partial line).
 * If the reader fell behind the ring, c->dropped grows by the lost count and reading
 * resumes at the oldest record. Never blocks. The caller must serialize against
 * klog_ring_push (hold the log lock) for the duration of the call. */
long ax_dmesg_read(struct ax_dmesg_cursor *c, const struct klog_ring *r, int max_level,
		   int fmt, char *buf, usize cap);

#endif
