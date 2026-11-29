/* SPDX-License-Identifier: MIT */
/* tests/host/percpu-layout/percpu_layout_asserts.h (L05-W08): the scheduler side's own, independent check of struct ax_percpu.
 *
 * WHAT: compile-time (_Static_assert) proof that the per-CPU fields the scheduler uses sit at the offsets, with the types and sizes,
 * that docs/SCHED-BLOCK-UNLOCK.md and docs/ASPACE-SWITCH.md assume. The numbers below are LITERALS on purpose: they are not taken from
 * the AX_PERCPU_* macros, so a change to ax/percpu.h or ax/percpu_layout.h that moves a field breaks THIS file, with the field's name.
 *
 * AGAINST WHICH HEADER: kernel/include/ax/percpu.h and ax/spinlock.h in main (they landed from agent/L04-W02-percpu3 f434bc0c and
 * agent/L04-W04-spin rev 3 2cfbfb1b): `union { raw[2]; struct ax_spinlock lock; } rq_lock`, typed `struct ax_spinlock *pending_unlock`,
 * `active_aspace` at 192. Include with -Ikernel/include. Against a tree whose percpu.h lacks these fields (an older checkout) this header
 * cannot compile, and tests/host/percpu-layout/run.sh reports SKIP (rc 77) there, never PASS.
 *
 * The list is an X-macro so test_percpu_layout.c can print/check the same table at run time. */
#ifndef AX_PERCPU_LAYOUT_ASSERTS_H
#define AX_PERCPU_LAYOUT_ASSERTS_H

#include <stddef.h>
#include <stdint.h>
#include <ax/percpu.h>

/* X(member, expected byte offset, expected sizeof(member)) */
#define AXV_PL_FIELDS(X) \
	X(current,        16,  8) \
	X(preempt_count,  32,  4) \
	X(need_resched,   36,  1) \
	X(idle,           64,  8) \
	X(slice_left,     72,  8) \
	X(last_switches,  80,  8) \
	X(total_switches, 88,  8) \
	X(pending_unlock, 96,  8) \
	X(saved_irq_flags, 104, 8) \
	X(switch_prev,    112, 8) \
	X(idle_sleeping,  120, 1) \
	X(sched_reserved, 121, 7) \
	X(rq_head,        128, 8) \
	X(rq_tail,        136, 8) \
	X(rq_ready_n,     144, 8) \
	X(rq_lock,        152, 16) \
	X(rq_reserved,    168, 24) \
	X(active_aspace,  192, 8)

#define AXV_PL_ASSERT(m, off, sz) \
	_Static_assert(offsetof(struct ax_percpu, m) == (off), "ax_percpu." #m " offset != " #off); \
	_Static_assert(sizeof(((struct ax_percpu *)0)->m) == (sz), "ax_percpu." #m " size != " #sz);
AXV_PL_FIELDS(AXV_PL_ASSERT)
#undef AXV_PL_ASSERT

/* the whole block */
_Static_assert(sizeof(struct ax_percpu) == 256, "sizeof(struct ax_percpu) != 256");
_Static_assert(_Alignof(struct ax_percpu) == 64, "alignof(struct ax_percpu) != 64");

/* the run-queue lock: the union must hold a struct ax_spinlock (8 B, 16 B with AX_SPIN_DEBUG) at the start of the slot, 8-aligned */
_Static_assert(sizeof(struct ax_spinlock) <= 16, "struct ax_spinlock does not fit the 16-byte rq_lock slot");
_Static_assert(sizeof(((struct ax_percpu *)0)->rq_lock.lock) <= 16, "rq_lock.lock larger than the slot");
_Static_assert(offsetof(struct ax_percpu, rq_lock.lock) == 152, "ax_percpu.rq_lock.lock offset != 152");
_Static_assert(offsetof(struct ax_percpu, rq_lock.lock) % _Alignof(struct ax_spinlock) == 0, "rq_lock.lock misaligned for struct ax_spinlock");
_Static_assert(offsetof(struct ax_percpu, rq_lock.lock) % 8 == 0, "rq_lock.lock not 8-aligned");

/* types (no casts allowed in sched.c: pc->rq_lock.lock and pc->pending_unlock are used as typed) */
#define AXV_PL_TYPE(m, T) \
	_Static_assert(_Generic(((struct ax_percpu *)0)->m, T: 1, default: 0), "ax_percpu." #m " is not of type " #T);
AXV_PL_TYPE(current,        struct ax_thread *)
AXV_PL_TYPE(idle,           struct ax_thread *)
AXV_PL_TYPE(switch_prev,    struct ax_thread *)
AXV_PL_TYPE(rq_head,        struct ax_thread *)
AXV_PL_TYPE(rq_tail,        struct ax_thread *)
AXV_PL_TYPE(pending_unlock, struct ax_spinlock *)
AXV_PL_TYPE(active_aspace,  struct ax_aspace *)
AXV_PL_TYPE(rq_lock.lock,   struct ax_spinlock)
AXV_PL_TYPE(preempt_count,  int32_t)
AXV_PL_TYPE(need_resched,   uint8_t)
AXV_PL_TYPE(idle_sleeping,  uint8_t)
AXV_PL_TYPE(slice_left,     uint64_t)
AXV_PL_TYPE(last_switches,  uint64_t)
AXV_PL_TYPE(total_switches, uint64_t)
AXV_PL_TYPE(rq_ready_n,     uint64_t)
#undef AXV_PL_TYPE

#endif
