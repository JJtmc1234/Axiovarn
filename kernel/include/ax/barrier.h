/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/barrier.h - memory barriers (T023, frozen API). Implementation: x86-64 inline asm,
 * host fallback via __sync_synchronize (owned by L11-W04).
 * x86 notes: stores are not reordered with other stores and loads not with other loads for
 * normal write-back memory, so ax_wmb/ax_rmb mostly matter for weakly ordered (WC,
 * non-temporal) accesses; ax_mb is needed to order a store before a later load. */
#ifndef AX_BARRIER_H
#define AX_BARRIER_H
#define ax_barrier() __asm__ volatile("" ::: "memory")   /* compiler barrier only */
#if defined(__x86_64__) || defined(__i386__)
#define ax_mb()  __asm__ volatile("mfence" ::: "memory")
#define ax_rmb() __asm__ volatile("lfence" ::: "memory")
#define ax_wmb() __asm__ volatile("sfence" ::: "memory")
#else
#define ax_mb()  __sync_synchronize()
#define ax_rmb() __sync_synchronize()
#define ax_wmb() __sync_synchronize()
#endif
#endif
