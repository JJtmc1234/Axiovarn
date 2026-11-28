/* SPDX-License-Identifier: MIT */
/* kmain for the first-userspace QEMU test (T043, L05-W13). run.sh copies this over kernel/core/main.c in its archive of THIS
 * checkout. Real pieces: arch_init, random_boot_init, ax_sched_boot_init (idle adoption + usermode init), ax_first_user_boot
 * (real ELF load, real thread, ring 3). TEST STAND-IN (not the kernel's): the syscall dispatch hook below plays W10's boot
 * ops (write, exit_group) until W10's ax_boot_exit slot exists; exit status 0 + "init: hello" in the output -> QEMU rc 33, anything
 * else -> rc 35. If ax_first_user_boot RETURNS (failure paths) the test kmain logs the errno and exits 35: never 33. */
#include <stdint.h>
#include <ax/printk.h>
#include <ax/serial.h>
#include <ax/arch.h>
#include <ax/random_boot.h>
#include <ax/sched_boot.h>
#include <ax/usermode.h>
#include <ax/first_user.h>
#ifdef AX_FU_REAL_BOOT_OPS
#include <ax/syscall_boot.h>   /* W10 boot ops table (write via console slot, exit via the boot exit slot) */
#endif

extern const unsigned char ax_selftest_elf[];
extern const unsigned long ax_selftest_elf_len;

static inline void outb(uint16_t p, uint8_t v) { __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(p)); }
static void finish(int pass)
{
	printk("AXV-TEST END first_user %s\n", pass ? "pass" : "fail");
	outb(0xf4, pass ? 0x10 : 0x11);
	for (;;) __asm__ volatile("cli; hlt");
}

#ifndef AX_FU_REAL_BOOT_OPS
static char out[256]; static unsigned outn;
#endif
#ifndef AX_FU_REAL_BOOT_OPS
static ax_sysret_t hook(ax_syscall_frame_t *f)
{
	switch (f->nr) {
	case 1:   /* write */
		if (f->arg[0] != 1 && f->arg[0] != 2) return -9;
		for (uint64_t i = 0; i < f->arg[2]; i++) {
			char c = ((const char *)(uintptr_t)f->arg[1])[i];
			if (outn < sizeof out - 1) out[outn++] = c;
			printk("%c", c);
		}
		return (ax_sysret_t)f->arg[2];
	case 60: case 231: {   /* exit, exit_group */
		static const char want[] = "init: hello";
		int hello = 0;
		for (unsigned i = 0; i + 11 <= outn; i++) {
			unsigned k = 0; while (k < 11 && out[i + k] == want[k]) k++;
			if (k == 11) hello = 1;
		}
		printk("# init exit status %d, hello=%d\n", (int)f->arg[0], hello);
		finish(hello && f->arg[0] == 0);
	}
	}
	printk("# unexpected syscall nr=%d\n", (int)f->nr);
	return -38;
}
#endif

void kmain(void)
{
	serial_init();
	printk("Axiovarn kernel booted\n");
#ifndef AX_FU_TEST_NO_RNG_BOOT
	random_boot_init();
#endif
	arch_init();
#ifdef AX_FU_REAL_BOOT_OPS   /* REAL path: dispatcher + W10 boot ops; no test hook. exit ends the run via W10's slot (rc 33 for 0, 35 otherwise) */
	printk("syscall: boot ops installed, %u slots\n", ax_syscall_boot_init());
#else
	ax_usermode_set_dispatch_hook(hook);
#endif
	ax_sched_boot_init();
	printk("AXV-TEST BEGIN first_user\n");
#ifdef AX_FU_TEST_NULL_IMAGE
	int r = ax_first_user_boot(0, 0);
#else
	int r = ax_first_user_boot(ax_selftest_elf, ax_selftest_elf_len);
#endif
	printk("first_user: failed %d\n", r);   /* only reached on failure */
	finish(0);
}
