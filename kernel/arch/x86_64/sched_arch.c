/* SPDX-License-Identifier: GPL-3.0-only */
/* x86-64 glue between the scheduler and the CPU/user-mode code. L05-W08.
 * Per-thread state the context switch does not save: FPU/SSE (FXSAVE area), FS base (musl TLS) and the
 * ring 3 -> ring 0 kernel stack (SYSCALL entry stack and TSS.RSP0). The FS/RSP0 part is only built when
 * W12's headers exist. FXSAVE needs CR4.OSFXSR|OSXMMEXCPT and CR0.EM=0 (set by the CPU init). */
#include <ax/sched.h>

void ax_arch_fpu_save(void *area)    { __asm__ volatile("fxsave (%0)"  : : "r"(area) : "memory"); }
void ax_arch_fpu_restore(void *area) { __asm__ volatile("fxrstor (%0)" : : "r"(area) : "memory"); }

#if __has_include(<ax/usermode.h>) && __has_include(<ax/arch_user.h>)
#include <ax/usermode.h>
#include <ax/arch_user.h>

static const struct ax_sched_arch_ops x86_ops = {
	.get_fs_base = ax_arch_get_fs_base,
	.set_fs_base = ax_arch_set_fs_base,
	.set_rsp0    = ax_usermode_set_kstack,
	.save_fpu    = ax_arch_fpu_save,
	.restore_fpu = ax_arch_fpu_restore,
};
#else
static const struct ax_sched_arch_ops x86_ops = {
	.save_fpu    = ax_arch_fpu_save,
	.restore_fpu = ax_arch_fpu_restore,
};
#endif

void ax_sched_arch_bind(void) { ax_sched_set_arch_ops(&x86_ops); }
