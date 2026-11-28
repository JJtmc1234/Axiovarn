/* SPDX-License-Identifier: GPL-3.0-only */
/* ax_spin_deadlock(): report and panic for AX_SPIN_DEBUG builds (T034, L04-W04).
 * Compiled only with -DAX_SPIN_DEBUG; panic path is L06's ax_panic (kernel/core/panic.c). */
#ifdef AX_SPIN_DEBUG
#include <stdint.h>
#include <ax/spinlock.h>
#include <ax/printk.h>
#include <ax/log.h>

void (*ax_spin_test_hook)(const struct ax_spinlock *lock);

void ax_spin_deadlock(const struct ax_spinlock *lock)
{
    /* Racy reads are fine: this is a post-mortem report. dbg_owner is a hint (the function the
     * lock call was inlined into), 0 means "free" (unlock/assert of a lock nobody holds). */
    printk("spinlock: deadlock or misuse on lock %p next=%u owner=%u holder-hint=%p\n",
           (const void *)lock, (unsigned)lock->next, (unsigned)lock->owner,
           (const void *)lock->dbg_owner);
    if (ax_spin_test_hook)
        ax_spin_test_hook(lock);          /* a test jumps out; normal code never sets it */
    ax_panic("spinlock: deadlock or misuse on lock %p (holder-hint %p)",
             (const void *)lock, (const void *)lock->dbg_owner);
}
#endif
