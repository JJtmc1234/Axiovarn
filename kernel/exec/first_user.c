/* SPDX-License-Identifier: GPL-3.0-only */
/* First userspace boot (T043, L05-W13): see kernel/include/ax/first_user.h. */
#ifdef AX_FIRST_USER_BOOT
#include <stddef.h>
#include <stdint.h>
#include <ax/first_user.h>
#include <ax/exec.h>
#include <ax/paging.h>
#include <ax/sched.h>
#include <ax/usermode.h>
#include <ax/cpu.h>
#include <ax/printk.h>
#include <ax/log.h>

#define FU_EINVAL 22
#define FU_ENOMEM 12

static uint64_t fu_entry, fu_sp;   /* one first-user boot per kernel run */

static void init_thread(void *arg)
{
	(void)arg;
	ax_enter_user(fu_entry, fu_sp);          /* noreturn */
	ax_panic("first_user: init thread returned");
}

static int canonical_user(uint64_t a) { return a >= AX_USER_MIN && a < AX_USER_MAX; }

int ax_first_user_boot(const void *elf, size_t len)
{
	if (!elf || len == 0) return -FU_EINVAL;
	const char *argv[] = { "/init", NULL }, *envp[] = { "PATH=/bin", NULL };
	struct ax_exec_args args = { argv, envp, "/init", {0}, 0, 0, 0, 0 };
	struct ax_exec_result res;

	struct ax_aspace *as = ax_aspace_new();
	if (!as) return -FU_ENOMEM;
	int r = ax_exec_load_aspace(as, elf, len, &args, &res);
	if (r < 0) { ax_aspace_destroy(as); return r; }
	/* second wall behind the parser's range checks: never enter ring 3 at a kernel-half, non-canonical or unaligned address */
	if (!canonical_user(res.entry) || !canonical_user(res.sp) || (res.sp & 15)) { ax_aspace_destroy(as); return -FU_EINVAL; }

	struct ax_thread *t =
#ifdef AX_FIRST_USER_TEST_FAIL_THREAD            /* test-only: simulate "no thread / kernel stack" */
	    NULL;
#else
	    ax_thread_create_suspended("init", init_thread, NULL);
#endif
	if (!t) { ax_aspace_destroy(as); return -FU_ENOMEM; }
	ax_thread_set_user(t, 0);
	fu_entry = res.entry; fu_sp = res.sp;
	printk("first_user: entry=0x%lx sp=0x%lx brk=0x%lx\n", res.entry, res.sp, res.brk_start);
	ax_aspace_switch(as);                    /* the scheduler does not switch CR3: one aspace; upper half copied by ax_aspace_new */
	ax_thread_start(t);
	ax_sti();
	for (;;) ax_sched_yield();               /* idle: never blocks, never exits */
}
#endif /* AX_FIRST_USER_BOOT */
