/* SPDX-License-Identifier: GPL-3.0-only */
/* ax_net_lock.h - interim lock wrapper for the socket layer (T033, S0, L10-W02). Design: docs/SOCKET-DESIGN.md D§4.2.
 *
 * Uniprocessor: "lock" = save RFLAGS and disable interrupts, "unlock" = restore them. Nesting works because each
 * unlock restores the state its own lock saw. SMP is NOT supported (AX_SOCK_SMP_TODO, S4 adds the build assert).
 * When L04's kernel/include/ax/spinlock.h lands, only this file changes (map to ax_spin_lock_irqsave/_irqrestore).
 *
 * Two builds, chosen by ONE macro, kernel path is the default when it is not set:
 *   kernel (default)   inline asm: save RFLAGS (pushfq; popq) and cli; restore with pushq; popfq..
 *   -DAX_HOST_TEST     no asm at all (cli in ring 3 raises #GP -> SIGSEGV -> a core dump notification): a modelled
 *                      "interrupt enable" flag, extern ax_net_host_irq_enabled, defined by tests/host/net/net_host.c. */
#ifndef AX_NET_LOCK_H
#define AX_NET_LOCK_H
#include <stdint.h>

struct ax_net_lock { int dummy; };
#define AX_NET_LOCK_INIT {0}

#ifdef AX_HOST_TEST
extern int ax_net_host_irq_enabled;      /* 1 = interrupts enabled (model) */
extern int ax_net_host_lock_depth;       /* currently held locks */
extern int ax_net_host_lock_calls;       /* total lock calls (proves the wrapper ran) */
static inline void ax_net_lock_irqsave(struct ax_net_lock *l, uint64_t *flags)
{
	(void)l;
	*flags = (uint64_t)ax_net_host_irq_enabled;
	ax_net_host_irq_enabled = 0;
	ax_net_host_lock_depth++;
	ax_net_host_lock_calls++;
}
static inline void ax_net_unlock_irqrestore(struct ax_net_lock *l, uint64_t flags)
{
	(void)l;
	ax_net_host_lock_depth--;
	ax_net_host_irq_enabled = (int)flags;
}
#else /* kernel build */
static inline void ax_net_lock_irqsave(struct ax_net_lock *l, uint64_t *flags)
{
	uint64_t f;
	(void)l;
	__asm__ volatile("pushfq; popq %0; cli" : "=r"(f) : : "memory", "cc");
	*flags = f;
}
static inline void ax_net_unlock_irqrestore(struct ax_net_lock *l, uint64_t flags)
{
	(void)l;
	__asm__ volatile("pushq %0; popfq" : : "r"(flags) : "memory", "cc");
}
#endif

#endif /* AX_NET_LOCK_H */
