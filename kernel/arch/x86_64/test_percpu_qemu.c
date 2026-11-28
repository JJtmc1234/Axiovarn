/* SPDX-License-Identifier: GPL-3.0-only */
/* QEMU test: ax_percpu_installed(), ax_percpu(), ax_cpu_index() on the BSP (T034, L04-W02). Build with -DAX_PERCPU_QTEST
 * LDFLAGS=--wrap=kmain (tests/qemu/percpu.sh). Exit: isa-debug-exit 0x10 = pass (rc 33), 0x11 = fail (rc 35). */
#ifdef AX_PERCPU_QTEST
#include <stdint.h>
#include <ax/cpu.h>
#include <ax/printk.h>
#include <ax/serial.h>
#include <ax/percpu.h>

static int fails;
#define CHECK(name, c) do { int ok_ = !!(c); printk("AXV-TEST %s percpu.%s\n", ok_ ? "PASS" : "FAIL", name); if (!ok_) fails++; } while (0)

void __wrap_kmain(void)
{
	serial_init();
	printk("Axiovarn kernel booted (percpu test build)\n");
	printk("AXV-TEST BEGIN percpu\n");
	CHECK("installed_is_0_before_anything", ax_percpu_installed() == 0);
	struct ax_percpu *p = ax_percpu_claim(7, 0);
	CHECK("claim_slot0_index0", p == &ax_percpu_array[0] && p->cpu_index == 0 && p->lapic_id == 7 && p->self == p);
	CHECK("installed_is_0_after_claim", ax_percpu_installed() == 0);
	ax_wrmsr(0xC0000101u, (uint64_t)(uintptr_t)p);   /* GS_BASE points at the block but it is not ONLINE yet */
	CHECK("installed_is_0_gs_set_but_not_online", ax_percpu_installed() == 0);
	ax_wrmsr(0xC0000101u, (uint64_t)(uintptr_t)(p + 1));   /* an unclaimed slot: self is NULL */
	CHECK("installed_is_0_unclaimed_slot", ax_percpu_installed() == 0);
	ax_percpu_install(p);
	CHECK("installed_is_1_after_install", ax_percpu_installed() == 1);
	CHECK("gs_accessor_self", ax_percpu() == p);
	p->online = AX_CPU_PARKED;                  /* an AP parks with GS installed */
	CHECK("installed_is_1_when_parked", ax_percpu_installed() == 1);
	p->online = AX_CPU_OFFLINE;
	CHECK("installed_is_0_when_offline", ax_percpu_installed() == 0);
	p->online = AX_CPU_ONLINE;
	CHECK("gs_accessor_index", ax_cpu_index() == 0);
	ax_wrmsr(0xC0000101u, 0x00007f0000001000ULL);   /* a user GS value */
	CHECK("installed_is_0_user_gs", ax_percpu_installed() == 0);
	ax_wrmsr(0xC0000101u, (uint64_t)(uintptr_t)p);
	CHECK("claim_again_same_lapic_same_block", ax_percpu_claim(7, 0) == p);
#ifdef AX_PERCPU_QTEST_DOUBLE
	printk("AXV-TEST percpu: second ax_percpu_install follows, it must panic\n");
	ax_percpu_install(p);                       /* must panic: "called twice" */
	printk("AXV-TEST FAIL percpu.second_install_returned\n");
	fails++;
#endif
	printk("AXV-TEST %s percpu (fails=%d)\n", fails ? "FAIL" : "PASS", fails);
	printk("AXV-TEST END percpu\n");
	__asm__ volatile("outb %0, %1" : : "a"((uint8_t)(fails ? 0x11 : 0x10)), "Nd"((uint16_t)0xf4));
	for (;;) __asm__ volatile("cli; hlt");
}
#endif
