/* SPDX-License-Identifier: GPL-3.0-only */
/* Real-boot scheduler bring-up (T008, L05-W08). See ax/sched_boot.h for the contract. Empty unless built
 * with -DAX_SCHED_BOOT, so the default kernel (and its boot log) is unchanged. */
#ifdef AX_SCHED_BOOT
#include <ax/sched_boot.h>
#include <ax/sched.h>
#include <ax/usermode.h>
#ifndef AX_HOST_TEST
#include <ax/printk.h>
#endif

static uint8_t boot_user_kstack[AX_BOOT_USER_KSTACK_SIZE] __attribute__((aligned(16)));
static uint64_t boot_top;      /* 0 = not initialised yet (also the idempotence guard) */

void ax_sched_boot_init(void)
{
	if (boot_top) return;                                       /* second call: no-op */
	uint64_t top = ((uint64_t)(uintptr_t)boot_user_kstack + AX_BOOT_USER_KSTACK_SIZE) & ~15ULL;
	ax_sched_init();                                            /* idle = this boot context */
	ax_sched_current()->kstack_top = top;                       /* informational: idle never runs ring 3 */
	ax_sched_arch_bind();
#ifndef AX_SCHED_TEST_BOOT_NO_USERMODE_INIT                     /* negative control only (tests/qemu/sched-boot.sh) */
	ax_usermode_init(top);
#endif
	boot_top = top;
#ifndef AX_HOST_TEST
	printk("Axiovarn sched: boot init done (idle adopted, usermode init, 16 KiB ring0 boot stack)\n");   /* only in AX_SCHED_BOOT builds */
#endif
}

uint64_t ax_sched_boot_kstack_top(void) { return boot_top; }
#endif
