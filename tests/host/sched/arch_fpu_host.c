/* SPDX-License-Identifier: MIT
 * Host-test stand-in for the x86-64 FPU primitives in kernel/arch/x86_64/sched_arch.c. The real glue is not
 * linked into the host test because it references W12's FS-base/RSP0 functions (usermode.h is on main now). */
void ax_arch_fpu_save(void *area)    { __asm__ volatile("fxsave (%0)"  : : "r"(area) : "memory"); }
void ax_arch_fpu_restore(void *area) { __asm__ volatile("fxrstor (%0)" : : "r"(area) : "memory"); }
