/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/sched_boot.h - real-boot scheduler bring-up (T008, L05-W08).
 *
 * Only exists when the kernel is built with -DAX_SCHED_BOOT (default OFF; with it off nothing here is
 * declared or linked and the boot log is unchanged).
 *
 * ax_sched_boot_init() runs on the BSP from kmain AFTER arch_init (GDT/IDT/mm up) and after the syscall ops
 * table is installed. It needs no interrupts and starts no timer or preemption. It
 *   1. ax_sched_init(): adopts the running boot context as the idle thread (id 0, RUNNING, never queued);
 *   2. ax_sched_arch_bind(): FS base, TSS.rsp0 and FXSAVE/FXRSTOR hooks for has_user threads;
 *   3. ax_usermode_init(top): EFER.SCE, STAR/LSTAR/SFMASK, GS bases, and the ring 0 entry stack = `top`.
 *
 * STACKS. The live boot stack is the 64 KiB static array in boot.c (kmain, arch_init and this function run on
 * it; rsp starts at its very top). It is NEVER given to TSS.rsp0 or the SYSCALL entry: a ring 3 interrupt or
 * SYSCALL would write onto frames of kernel code that is still running there. Instead this file owns a
 * dedicated, 16-byte aligned, AX_BOOT_USER_KSTACK_SIZE (16 KiB) static ring 0 stack, `boot_user_kstack`.
 * It is a SINGLE-CPU boot stack, shared by SYSCALL entry (percpu.kstack_top) and TSS.rsp0, i.e. it serves
 * exactly one user context at a time (the first one entered with ax_enter_user, or any thread before the
 * scheduler hook installs its own stack with ax_usermode_set_kstack). Every thread created with
 * ax_thread_set_user gets its own kernel stack through the scheduler hook; this stack is only the boot one.
 * NOTE: this is a robustness choice, NOT the fix for L04's ring 3 #GP (that was the STAR/SS selector bug
 * found by W12). A dedicated stack just means the ring 0 entry never lands on live kmain frames.
 *
 * IDEMPOTENT: a second call is a silent no-op (not a panic: a repeated init must not kill the boot log).
 * Call it from the boot CPU only, interrupts off, once. Not SMP-safe (there is no SMP yet).
 */
#ifndef AX_SCHED_BOOT_H
#define AX_SCHED_BOOT_H

#ifdef AX_SCHED_BOOT
#include <stdint.h>

#define AX_BOOT_USER_KSTACK_SIZE 16384

void ax_sched_boot_init(void);

/* Top (initial rsp, 16-aligned) of the dedicated boot ring 0 stack; 0 before ax_sched_boot_init(). */
uint64_t ax_sched_boot_kstack_top(void);
#endif

#endif
