/* SPDX-License-Identifier: GPL-3.0-only */
/* The boot ops table of the syscall dispatcher (T014/T008, L05-W10). See docs/BOOT-OPS.md.
 *
 * ax_syscall_boot_init() installs the table built ONLY from backends that exist in main. It needs neither the heap
 * nor the pmm (a static const table and ax_syscall_init()), so it may run right after arch_init()/random_boot_init().
 * Every other slot stays NULL, which the dispatcher answers with -ENOSYS (EBADF for close/dup/dup2 and unbound fds). */
#ifndef AX_SYSCALL_BOOT_H
#define AX_SYSCALL_BOOT_H

#include <ax/syscall_dispatch.h>

/* The slots the boot table fills, as an X-macro (the host test checks that no OTHER slot is non-NULL).
 * console_write is INTERIM and absent under -DAX_BOOT_NO_CONSOLE (then the count is one less). */
#define AX_BOOT_OPS_SLOTS(X) \
	X(arch_copy_from_user) X(arch_copy_to_user) X(set_fs_base) X(get_fs_base) X(random_fill) X(console_write) X(exit)

extern const ax_syscall_ops_t ax_syscall_ops_boot;

/* ax_syscall_init(&ax_syscall_ops_boot). Under AX_SYSCALL_BOOT only, kmain calls it and prints
 * "syscall: boot ops installed, N slots" with the returned count (number of listed non-NULL slots). */
unsigned ax_syscall_boot_init(void);

#endif
