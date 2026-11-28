/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Default RNG lock for the KERNEL build (T020, L16-W02).
 *
 * random.h includes this only when the build is freestanding (the kernel is
 * built with -ffreestanding, so __STDC_HOSTED__ is 0) and AX_HOST_TEST is not
 * defined, and only if the includer has not defined RNG_LOCK itself. Host
 * builds keep the no-op default in random.h, so tests/host/random is unchanged.
 *
 * LIMIT: this disables interrupts on the current CPU. That stops a task from
 * being preempted inside the generator (same-CPU interleaving, e.g. two tasks
 * reading the same key and nonce, or an IRQ handler calling the RNG mid-update).
 * Status today: the plain getrandom syscall path already runs with IF=0 (SFMASK
 * clears IF, no sti on the entry path), so a timer tick cannot preempt it on
 * main now. This is hardening that matters for later cases: a blocking
 * getrandom, any RNG caller running with IF=1 (e.g. rng_add_entropy from a
 * handler or thread), and SMP.
 * It does NOT exclude other CPUs. SMP needs a real spinlock around the
 * irq-save before more than one CPU runs kernel code.
 */
#ifndef AX_RANDOM_LOCK_H
#define AX_RANDOM_LOCK_H

#include <stdint.h>
#include <ax/sched.h>

/* The flags local in random.c is `unsigned long`; it must hold a uint64_t. */
_Static_assert(sizeof(unsigned long) >= sizeof(uint64_t),
	       "RNG_LOCK flags (unsigned long) must hold ax_sched_irq_save()");

#define RNG_LOCK(flags)   ((flags) = ax_sched_irq_save())
#define RNG_UNLOCK(flags) ax_sched_irq_restore(flags)

#endif
