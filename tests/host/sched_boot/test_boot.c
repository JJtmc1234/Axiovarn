/* SPDX-License-Identifier: MIT */
/* Host test for sched_boot.c with a fake arch. HOST-TESTED only. */
#include <stdio.h>
#include <stdint.h>
#include <sys/prctl.h>
#include <ax/sched.h>
#include <ax/sched_boot.h>

long stub_live_allocs(void);
static int fails, passes;
#define CHECK(name, cond) do { if (cond) { passes++; printf("AXV-TEST PASS sched_boot.%s\n", name); } \
	else { fails++; printf("AXV-TEST FAIL sched_boot.%s\n", name); } } while (0)

static int um_calls, bind_calls; static uint64_t um_top;
void ax_usermode_init(uint64_t top) { um_calls++; um_top = top; }
void ax_sched_arch_bind(void) { bind_calls++; }

int main(void)
{
	prctl(PR_SET_DUMPABLE, 0);
	printf("AXV-TEST BEGIN sched_boot\n");
	CHECK("top-zero-before-init", ax_sched_boot_kstack_top() == 0);
	ax_sched_boot_init();
	struct ax_thread *me = ax_sched_current();
	CHECK("idle-adopted", me && me->id == 0 && me->state == AX_THREAD_RUNNING && ax_sched_ready_count() == 0);
	CHECK("arch-bound-once", bind_calls == 1);
	CHECK("usermode-init-called-once", um_calls == 1);
	CHECK("top-16-aligned-and-nonzero", um_top != 0 && (um_top & 15) == 0 && um_top == ax_sched_boot_kstack_top());
	CHECK("idle-kstack-top-set-not-has-user", me->kstack_top == um_top && me->has_user == 0);
	/* the dedicated stack is not the live (host) stack: the address of a local is nowhere near [top-16K, top) */
	volatile int local; uint64_t lv = (uint64_t)(uintptr_t)&local;
	CHECK("top-not-live-stack", !(lv >= um_top - AX_BOOT_USER_KSTACK_SIZE && lv < um_top));
	uint64_t t1 = um_top;
	ax_sched_boot_init();
	CHECK("second-call-noop", bind_calls == 1 && um_calls == 1 && um_top == t1 && ax_sched_current() == me);
	printf("AXV-TEST END sched_boot pass=%d fail=%d skip=0\n", passes, fails);
	return fails ? 1 : 0;
}
