/* SPDX-License-Identifier: GPL-3.0-only */
/* First userspace boot (T043, L05-W13). Only exists with -DAX_FIRST_USER_BOOT (default OFF); the default kernel image
 * contains none of it. Requires -DAX_SCHED_BOOT (the boot context is the idle thread; init runs as a real thread) and
 * -DAX_EXEC_ENABLE. */
#ifndef AX_FIRST_USER_H
#define AX_FIRST_USER_H
#include <stddef.h>

#ifdef AX_FIRST_USER_BOOT
#ifndef AX_SCHED_BOOT
#error "AX_FIRST_USER_BOOT needs AX_SCHED_BOOT (ax_sched_boot_init has set up usermode and the idle context)"
#endif
#ifndef AX_EXEC_ENABLE
#error "AX_FIRST_USER_BOOT needs AX_EXEC_ENABLE"
#endif

/* Load the static ET_EXEC ELF at `elf` (len bytes, in memory) as PID-1-like /init and run it in ring 3.
 *
 * Call from kmain AFTER random_boot_init() and ax_sched_boot_init() (and ax_syscall_boot_init() if init should make syscalls).
 *
 * RETURNS ONLY ON FAILURE, a negative errno (the ax_exec_load_aspace errors: -ENOEXEC family, -ENOMEM, -EAGAIN for an unseeded
 * RNG without AX_EXEC_INSECURE_AT_RANDOM, -E2BIG, ...; -EINVAL for a bad argument or an entry/stack outside user space; -ENOMEM for
 * no thread). On failure nothing user-visible stays behind (the half-built address space is destroyed, CR3 is unchanged), so the
 * caller can log and shut down with a non-zero status.
 *
 * ON SUCCESS IT NEVER RETURNS: init runs as a real scheduler thread (ring 3 entry wrapper), and the calling boot context parks as
 * the idle thread (ax_sti(); loop ax_sched_yield()) and never blocks or exits. If the init thread's entry wrapper ever returned
 * (it cannot: ax_enter_user is noreturn) the kernel panics with "first_user: init thread returned". When init exits, the
 * boot-ops exit slot decides what happens (test shutdown with the exit status, or a panic-style halt): not this function's job.
 * The address space, ELF pages and stacks are intentionally leaked (no teardown at the end of the boot slice). */
int ax_first_user_boot(const void *elf, size_t len);
#endif /* AX_FIRST_USER_BOOT */
#endif
