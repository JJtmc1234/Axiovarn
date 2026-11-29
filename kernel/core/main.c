/* SPDX-License-Identifier: GPL-3.0-only */
#include <ax/printk.h>
#include <ax/serial.h>
#include <ax/bootcheck.h>
#include <ax/arch.h>
#include <ax/random_boot.h>
#ifdef AX_SYSCALL_BOOT
#include <ax/syscall_boot.h>
#endif
#ifdef AX_SCHED_BOOT
#include <ax/sched_boot.h>
#endif
#include <ax/klog.h>
#include <ax/pci.h>
#include <ax/boot.h>
#include <ax/boot_requests.h>
#include <ax/fb.h>
#include <ax/console.h>
#include <ax/console_boot.h>
#include <ax/console_start.h>

/* Console bring-up (T007, L03): sinks for serial and the boot framebuffer, then the log tee.
 * Runs after arch_init (mm up) so the framebuffer is mapped. ax_log_get_sink is a weak
 * reference in the console, so the order with klog_init() is free. */
static void console_bringup(void)
{
	struct ax_fb_info fbi;
	const struct ax_fb_info *fb = NULL;
	const struct limine_framebuffer *f = ax_boot_framebuffer();

	if (f) {
		fbi.addr = f->address;
		fbi.width = (uint32_t)f->width;
		fbi.height = (uint32_t)f->height;
		fbi.pitch = (uint32_t)f->pitch;
		fbi.bpp = f->bpp;
		fbi.red_size = f->red_mask_size;     fbi.red_shift = f->red_mask_shift;
		fbi.green_size = f->green_mask_size; fbi.green_shift = f->green_mask_shift;
		fbi.blue_size = f->blue_mask_size;   fbi.blue_shift = f->blue_mask_shift;
		fb = &fbi;
	}
	ax_console_boot_init(fb);
	ax_console_log_attach();
	printk("console: attached (fb=%s)\n", fb ? "yes" : "none");
}

void kmain(void)
{
	serial_init();
	klog_init();   /* static ring, no allocator; banner below stays the first line */
	printk("Axiovarn kernel booted\n");
	arch_init();                    /* GDT/IDT, mm bring-up (AX_ARCH_ENABLE_MM) */
#ifdef AX_PANIC_TEST_FAULT   /* test builds only (tests/qemu/panic-hardened.sh): a deliberate kernel fault to exercise the panic dump; 1 = #PF at an unmapped user-range address, 2 = #UD */
	{
#if AX_PANIC_TEST_FAULT == 1
		volatile unsigned long *p = (volatile unsigned long *)0x1000;
		(void)*p;
#else
		__asm__ volatile("ud2");
#endif
	}
#endif
	random_boot_init();             /* L16 T020: seed the RNG, before anything needs random bytes */
#ifdef AX_KSTACK_RAND_PROBE   /* test builds only (tests/qemu/kstack-rand.sh): prints the first stack VA, so never in a normal build */
	{ extern void ax_kstack_rand_probe(void); ax_kstack_rand_probe(); }
#endif
#ifdef AX_SYSCALL_BOOT   /* default OFF: boot log is byte-identical to a kernel without this block */
	printk("syscall: boot ops installed, %u slots\n", ax_syscall_boot_init());
#endif
#ifdef AX_SCHED_BOOT     /* default OFF: adopts the boot context, usermode init; no timer, no preemption */
	ax_sched_boot_init();
#endif
	console_bringup();
	ax_pci_init();                  /* T022 (L01): after mm bring-up (ECAM needs mapping, else legacy 0xCF8); never fatal */
	bootcheck_run();
#ifdef AX_BOOT_TEST
	(void)ax_pci_selftest();        /* prints AXV-TEST pci suite; failures show in its END line */
#ifdef AXV_SELFTEST
	{ extern unsigned axv_test_mmio_pci(void); (void)axv_test_mmio_pci(); }   /* L04-W06: high BAR via PCI */
#endif
#endif
#ifdef CONFIG_KLOG_DEBUG
	klog_dump_json();
#endif
	bootcheck_finish();
#ifdef AX_CONSOLE_START  /* default OFF: ax_console_start() never returns (debug shell, input polling) */
	ax_console_start();
#endif
	for (;;)
		__asm__ volatile("hlt");
}
