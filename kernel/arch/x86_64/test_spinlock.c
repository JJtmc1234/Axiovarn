/* SPDX-License-Identifier: GPL-3.0-only */
/* Suite arch_x86_64_spinlock (T034, L04-W04). Built only with -DAXV_SPINLOCK_SELFTEST=1 (and
 * -DAXV_SELFTEST=1 -DAX_ARCH_ENABLE_INTERRUPTS=1 so it runs on the BSP with IF=1 after arch_init).
 * Real RFLAGS.IF behavior of irqsave/irqrestore, trylock on a held lock, assert_held, and (with
 * -DAX_SPIN_DEBUG) a deliberate double lock caught by the watchdog path through
 * ax_spin_test_hook, which jumps back to the test instead of panicking.
 * Checks that need AX_SPIN_DEBUG, or SMP semantics for trylock, report SKIP otherwise.
 * It is called through a link-time wrap of ax_arch_selftest (see tests/qemu/spinlock.sh). */
#ifdef AXV_SPINLOCK_SELFTEST
#include <stdint.h>
#include <ax/spinlock.h>
#include "test_axv.h"

/* Minimal setjmp/longjmp (callee-saved regs, rsp, rip) so the test can leave the noreturn hook. */
struct kjb { uint64_t rbx, rbp, r12, r13, r14, r15, rsp, rip; };
int axv_ksetjmp(struct kjb *jb) __attribute__((returns_twice));
void axv_klongjmp(struct kjb *jb) __attribute__((noreturn));
__asm__(
	".text\n.globl axv_ksetjmp\naxv_ksetjmp:\n"
	"	movq %rbx,0(%rdi)\n	movq %rbp,8(%rdi)\n	movq %r12,16(%rdi)\n	movq %r13,24(%rdi)\n"
	"	movq %r14,32(%rdi)\n	movq %r15,40(%rdi)\n	leaq 8(%rsp),%rax\n	movq %rax,48(%rdi)\n"
	"	movq (%rsp),%rax\n	movq %rax,56(%rdi)\n	xorl %eax,%eax\n	ret\n"
	".globl axv_klongjmp\naxv_klongjmp:\n"
	"	movq 0(%rdi),%rbx\n	movq 8(%rdi),%rbp\n	movq 16(%rdi),%r12\n	movq 24(%rdi),%r13\n"
	"	movq 32(%rdi),%r14\n	movq 40(%rdi),%r15\n	movq 48(%rdi),%rsp\n	movl $1,%eax\n	jmp *56(%rdi)\n");

static inline uint64_t rflags(void)
{
	uint64_t f;
	__asm__ volatile("pushfq; popq %0" : "=r"(f) : : "memory");
	return f;
}
#define IF_SET() ((rflags() & 0x200) != 0)

#ifdef AX_SPIN_DEBUG
static struct kjb jb;
static volatile unsigned hook_hits;
static const struct ax_spinlock *volatile hook_lock;
static void test_hook(const struct ax_spinlock *l)
{
	hook_hits++;
	hook_lock = l;
	axv_klongjmp(&jb);	/* controlled exit instead of ax_panic */
}
#endif

/* trylock on a held lock fails when it really excludes: SMP builds, or UP with debug tracking. */
#if AX_ARCH_ENABLE_SMP || defined(AX_SPIN_DEBUG)
#define TRY_FAILS_WHEN_HELD 1
#else
#define TRY_FAILS_WHEN_HELD 0
#endif

unsigned axv_test_spinlock(void)
{
	struct axv_suite s;
	axv_begin(&s, "arch_x86_64_spinlock");
	static struct ax_spinlock a = AX_SPINLOCK_INIT, b = AX_SPINLOCK_INIT;
	uint64_t fa = 0, fb = 0;

	axv_check(&s, "interrupts_on_at_start", IF_SET());

	/* IF set -> cleared inside -> restored */
	ax_spin_lock_irqsave(&a, &fa);
	axv_check(&s, "irqsave_clears_if", !IF_SET());
	axv_check(&s, "irqsave_flags_had_if", (fa & 0x200) != 0);
	ax_spin_unlock_irqrestore(&a, fa);
	axv_check(&s, "irqrestore_sets_if", IF_SET());

	/* IF clear stays clear */
	__asm__ volatile("cli" : : : "memory");
	ax_spin_lock_irqsave(&a, &fa);
	ax_spin_unlock_irqrestore(&a, fa);
	axv_check(&s, "if_clear_stays_clear", !IF_SET() && (fa & 0x200) == 0);
	__asm__ volatile("sti" : : : "memory");

	/* nesting LIFO */
	ax_spin_lock_irqsave(&a, &fa);
	ax_spin_lock_irqsave(&b, &fb);
	ax_spin_unlock_irqrestore(&b, fb);
	axv_check(&s, "nested_inner_restore_keeps_if_off", !IF_SET());
	ax_spin_unlock_irqrestore(&a, fa);
	axv_check(&s, "nested_outer_restore_sets_if", IF_SET());

	/* trylock on a held lock */
	ax_spin_init(&a);
	if (TRY_FAILS_WHEN_HELD) {
		ax_spin_lock(&a);
		axv_check(&s, "trylock_held_fails", ax_spin_trylock(&a) == 0);
		uint64_t f = 0xdead;
		int r = ax_spin_trylock_irqsave(&a, &f);
		axv_check(&s, "trylock_irqsave_held_fails_if_restored", r == 0 && IF_SET() && f == 0xdead);
		ax_spin_unlock(&a);
	} else {
		axv_skip(&s, "trylock_held_fails");
		axv_skip(&s, "trylock_irqsave_held_fails_if_restored");
	}
	axv_check(&s, "trylock_free_succeeds", ax_spin_trylock(&a) == 1);
	ax_spin_unlock(&a);
	{
		uint64_t f = 0;
		int ok = ax_spin_trylock_irqsave(&a, &f);
		axv_check(&s, "trylock_irqsave_free_disables_if", ok == 1 && !IF_SET());
		if (ok) ax_spin_unlock_irqrestore(&a, f);
		axv_check(&s, "trylock_irqsave_free_restores_if", IF_SET());
	}
	axv_check(&s, "tickets_balanced", !AX_ARCH_ENABLE_SMP || a.next == a.owner);

	/* hand-off pairing: lock_irqsave, release with handoff_release only, restore with irq_restore */
	ax_spin_lock_irqsave(&b, &fb);
	ax_spin_handoff_release(&b);
	axv_check(&s, "handoff_release_leaves_if_off", !IF_SET());
	ax_spin_irq_restore(fb);
	axv_check(&s, "handoff_restore_sets_if", IF_SET());
	axv_check(&s, "handoff_lock_free_after", ax_spin_trylock(&b) == 1);
	ax_spin_unlock(&b);

#ifdef AX_SPIN_DEBUG
	/* assert_held with the lock held reports nothing */
	ax_spin_init(&a);
	ax_spin_test_hook = test_hook;
	hook_hits = 0;
	ax_spin_lock(&a);
	ax_spin_assert_held(&a);
	axv_check(&s, "assert_held_ok_when_held", hook_hits == 0);
	ax_spin_unlock(&a);
	/* assert_held on a free lock is reported (controlled via the hook) */
	if (axv_ksetjmp(&jb) == 0)
		ax_spin_assert_held(&a);
	axv_check(&s, "assert_held_reports_when_free", hook_hits == 1 && hook_lock == &a);
	/* unlock of a free lock is reported */
	if (axv_ksetjmp(&jb) == 0)
		ax_spin_unlock(&a);
	axv_check(&s, "unlock_free_reported", hook_hits == 2 && hook_lock == &a);
	/* deliberate double lock: UP detects at once, SMP after AX_SPIN_LIMIT spins; the hook returns
	 * control here, so this is a controlled result and not a panic/hang */
	ax_spin_init(&a);
	ax_spin_lock(&a);
	if (axv_ksetjmp(&jb) == 0)
		ax_spin_lock(&a);	/* never returns normally */
	axv_check(&s, "double_lock_caught_by_watchdog", hook_hits == 3 && hook_lock == &a);
	ax_spin_test_hook = 0;
	ax_spin_init(&a);
	axv_check(&s, "if_still_on_after_hook_exits", IF_SET());
#else
	axv_skip(&s, "assert_held_ok_when_held");
	axv_skip(&s, "assert_held_reports_when_free");
	axv_skip(&s, "unlock_free_reported");
	axv_skip(&s, "double_lock_caught_by_watchdog");
	axv_skip(&s, "if_still_on_after_hook_exits");
#endif
	axv_end(&s);
	return s.fail;
}

/* Linked in place of ax_arch_selftest with --wrap=ax_arch_selftest: runs the existing suites, then ours. */
unsigned __real_ax_arch_selftest(void);
unsigned __wrap_ax_arch_selftest(void)
{
	unsigned f = __real_ax_arch_selftest();
	f += axv_test_spinlock();
	return f;
}
#endif
