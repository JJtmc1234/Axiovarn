/* SPDX-License-Identifier: MIT */
/* kmode.c - every kernel/net header compiled with the KERNEL flags and -DAX_NET_ENABLE=1 (what a gated kernel build
 * does). S0 has no kernel .c, so without this TU a break in kernel mode would stay hidden until S1. Compiled by
 * build_and_run.sh with clang --target=x86_64-unknown-none-elf -ffreestanding -Werror; the object is then searched for the
 * lock instructions. */
#include "ax_net_limits.h"
#include "ax_net_lock.h"
#include "ax_net_compat.h"
#include "net_api.h"

static struct ax_net_lock g_lock = AX_NET_LOCK_INIT;
uint64_t kmode_probe(void)
{
	uint64_t f;
	ax_net_lock_irqsave(&g_lock, &f);
	ax_net_unlock_irqrestore(&g_lock, f);
	return f + AX_SCM_MAX_FD + sizeof(struct ax_msghdr);
}
