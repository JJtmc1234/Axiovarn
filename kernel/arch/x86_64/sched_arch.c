/* x86-64 glue between the scheduler and W12's user-mode support. L05-W08.
 * Per-thread state the context switch does not save: FS base (musl TLS) and the ring 3 -> ring 0
 * kernel stack (SYSCALL entry stack and TSS.RSP0). Only built when those headers exist. */
#include <ax/sched.h>
#if __has_include(<ax/usermode.h>) && __has_include(<ax/arch_user.h>)
#include <ax/usermode.h>
#include <ax/arch_user.h>

static const struct ax_sched_arch_ops x86_ops = {
	.get_fs_base = ax_arch_get_fs_base,
	.set_fs_base = ax_arch_set_fs_base,
	.set_rsp0    = ax_usermode_set_kstack,
};

void ax_sched_arch_bind(void) { ax_sched_set_arch_ops(&x86_ops); }
#else
void ax_sched_arch_bind(void) { }
#endif
