/* SPDX-License-Identifier: GPL-3.0-only */
/* Real-kernel binding of ax_syscall_ops_t to the process model (W11) and arch pieces.
 * Compiles to nothing until <ax/proc.h> exists (W11 branch). The execve op needs no work here:
 * ax_proc_sys_execve() calls proc_execve(), whose ops.exec_load is W13's ax_exec_op_load
 * (set in W11's ax_proc_sched_ops, kernel/proc/proc_sched.c). Fields not listed stay NULL
 * (ENOSYS) until their owner supplies them: console (L06/L07), mm (L04), vfs (L07),
 * arch copy with fixup (W12, ax/fixup.h), entropy (unassigned). Boot code copies this
 * struct, fills the rest, and calls ax_syscall_init(). */
#include <ax/syscall_dispatch.h>

#if defined(__has_include)
#if __has_include(<ax/proc.h>)
#include <ax/proc.h>

const ax_syscall_ops_t ax_syscall_ops_proc = {
    .getpid = ax_proc_sys_getpid,
    .getppid = ax_proc_sys_getppid,
    .exit = ax_proc_sys_exit,
    .fork = ax_proc_sys_fork,
    .clone = ax_proc_sys_clone,
    .wait4 = ax_proc_sys_wait4,
    .execve = ax_proc_sys_execve,
    .fd_close = ax_proc_sys_fd_close,
    .dup = ax_proc_sys_dup,
    .dup2 = ax_proc_sys_dup2,
    .set_tid_address = ax_proc_sys_set_tid_address,
    .procinfo = ax_proc_sys_procinfo,
};
#endif
#endif
