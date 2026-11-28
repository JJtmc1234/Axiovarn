/* SPDX-License-Identifier: GPL-3.0-only */
/* Syscall dispatcher: tables, registration, ENOSYS default. See docs/SYSCALL-KERNEL.md. */
#include <ax/syscall_dispatch.h>

static ax_syscall_entry_t linux_tab[AX_SYSCALL_LINUX_TABLE_SIZE];
static ax_syscall_entry_t native_tab[AX_SYSCALL_NATIVE_TABLE_SIZE];
/* "already reported" flags so an unknown nr is logged once, not per call */
static uint8_t seen_linux[AX_SYSCALL_LINUX_TABLE_SIZE];
static uint8_t seen_native[AX_SYSCALL_NATIVE_TABLE_SIZE];

const ax_syscall_ops_t *ax_ops; /* set by ax_syscall_init, read by handlers */

static ax_syscall_entry_t *slot(uint64_t nr, uint8_t **seen)
{
    if (nr <= AX_SYS_LINUX_LAST) {
        if (seen) *seen = &seen_linux[nr];
        return &linux_tab[nr];
    }
    if (nr >= AX_SYS_NATIVE_FIRST && nr <= AX_SYS_NATIVE_LAST) {
        if (seen) *seen = &seen_native[nr - AX_SYS_NATIVE_FIRST];
        return &native_tab[nr - AX_SYS_NATIVE_FIRST];
    }
    return NULL; /* 512..4095 and > AX_SYS_NATIVE_LAST: reserved */
}

int ax_syscall_register(uint64_t nr, const ax_syscall_entry_t *entry)
{
    ax_syscall_entry_t *e = slot(nr, NULL);
    if (!e || !entry || !entry->fn)
        return -AX_EINVAL;
    if (e->fn)
        return -AX_EEXIST;
    *e = *entry;
    return 0;
}

const ax_syscall_entry_t *ax_syscall_lookup(uint64_t nr)
{
    ax_syscall_entry_t *e = slot(nr, NULL);
    return (e && e->fn) ? e : NULL;
}

ax_sysret_t ax_syscall_dispatch(ax_syscall_frame_t *f)
{
    uint8_t *seen = NULL;
    ax_syscall_entry_t *e = slot(f->nr, &seen);
    if (e && e->fn)
        return e->fn(f);
    if (seen && !*seen) {
        *seen = 1;
        if (ax_ops && ax_ops->unknown_syscall)
            ax_ops->unknown_syscall(f->nr);
    }
    return AX_ERR(AX_ENOSYS);
}
