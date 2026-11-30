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
#include <ax/power.h>
#include <ax/power_button.h>
#include <ax/xhci.h>
#include <ax/boot.h>
#include <ax/boot_requests.h>
#include <ax/fb.h>
#include <ax/console.h>
#include <ax/console_boot.h>
#include <ax/console_start.h>
#ifdef AX_USERSPACE_BOOT
#include <ax/log.h>
#include <ax/mini_cpio.h>
#include <ax/first_user.h>   /* needs -DAX_FIRST_USER_BOOT -DAX_SCHED_BOOT -DAX_EXEC_ENABLE (T043) */
#endif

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

#ifdef AX_USERSPACE_BOOT
#ifndef AX_FIRST_USER_BOOT
#error "AX_USERSPACE_BOOT needs AX_FIRST_USER_BOOT (L05's ax_first_user_boot)"
#endif
/* T043: the Limine initramfs module -> /init -> ring 3. Never returns: success runs init (it ends the VM through the boot
 * ops exit), every failure is a panic with a fixed line (test builds exit 35, so a missing /init cannot look like a pass).
 * Interim lookup is the minimal cpio reader; L07's real rootfs replaces it behind the same (ptr,len) of one ELF. */
static void userspace_boot(void)
{
	size_t mlen = 0, elen = 0;
	const void *mod = ax_boot_module("/boot/initramfs.cpio", &mlen);
	const void *elf = 0;
	int r;

	if (!mod && ax_boot_module("/boot/initramfs.cpio.gz", &mlen))
		ax_panic("userspace: initramfs is gzip, the early reader needs a raw newc cpio");
	if (!mod)
		ax_panic("userspace: no initramfs module");
	r = ax_mini_cpio_find(mod, mlen, "init", &elf, &elen);
	if (r == AX_MINI_CPIO_ENOENT)
		ax_panic("userspace: /init not found in initramfs");
	if (r)
		ax_panic("userspace: initramfs unreadable (%d)", r);
	printk("userspace: starting /init (%u bytes)\n", (unsigned)elen);
	r = ax_first_user_boot(elf, elen);
	ax_panic("userspace: /init failed to start (%d)", r);
}
#endif

void kmain(void)
{
	serial_init();
	klog_init();   /* static ring, no allocator; banner below stays the first line */
	printk("Axiovarn kernel booted\n");
	random_boot_init();             /* L16 T020: seed the RNG first so arch_init's first MMIO mappings can be randomised (L04 KASLR);
	                                 * consumers fall back to a fixed layout while rng_seed_state() < 2 */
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
#ifdef AX_KSTACK_RAND_PROBE   /* test builds only (tests/qemu/kstack-rand.sh): prints the first stack VA, so never in a normal build */
	{ extern void ax_kstack_rand_probe(void); ax_kstack_rand_probe(); }
#endif
#ifdef AX_MMIO_RAND_PROBE   /* test builds only (tests/qemu/mmio-rand.sh): prints the LAPIC MMIO VA, never in a normal build */
	{ extern void ax_mmio_rand_probe(void); ax_mmio_rand_probe(); }
#endif
#ifdef AX_SYSCALL_BOOT   /* default OFF: boot log is byte-identical to a kernel without this block */
	printk("syscall: boot ops installed, %u slots\n", ax_syscall_boot_init());
#endif
#ifdef AX_SCHED_BOOT     /* default OFF: adopts the boot context, usermode init; no timer, no preemption */
	ax_sched_boot_init();
#endif
	console_bringup();
	ax_pci_init();                  /* T022 (L01): after mm bring-up (ECAM needs mapping, else legacy 0xCF8); never fatal */
	(void)ax_power_init();            /* T031 (L01): FADT/S5 for shutdown+reboot (needs mm: maps the DSDT); one ax_power: line, never fatal */
#ifdef AX_POWER_BUTTON_START   /* default OFF, run-time test of the ACPI power button (tests/boot/power-q35-run.sh button): arms the SCI, never shuts down */
#if !defined(AX_ARCH_ENABLE_INTERRUPTS) || !AX_ARCH_ENABLE_INTERRUPTS
#error "AX_POWER_BUTTON_START needs -DAX_ARCH_ENABLE_INTERRUPTS=1 (the SCI is routed through the I/O APIC)"
#endif
#if defined(AX_BOOT_TEST) || defined(AX_POWER_SELFTEST_MODE)
#error "AX_POWER_BUTTON_START cannot be combined with AX_BOOT_TEST or AX_POWER_SELFTEST_MODE (their exit paths leave the CPU with interrupts off)"
#endif
	(void)ax_power_button_start();  /* after ax_power_init (else AX_PB_E_ACPI_MODE); one 'power:' line */
	__asm__ volatile("sti" ::: "memory");   /* explicit and idempotent: presses are delivered while kmain idles in the hlt loop */
#endif
#ifdef AX_USERSPACE_BOOT  /* default OFF: runs /init from the initramfs and never returns */
	userspace_boot();
#endif
	bootcheck_run();
#ifdef AX_BOOT_TEST
	(void)ax_pci_selftest();        /* prints AXV-TEST pci suite; failures show in its END line */
	(void)ax_xhci_selftest();       /* T031 slice B (L01): AXV-TEST xhci suite; 'xhci: none' + pass when no controller; never panics */
#ifdef AXV_SELFTEST
	{ extern unsigned axv_test_mmio_pci(void); (void)axv_test_mmio_pci(); }   /* L04-W06: high BAR via PCI */
#endif
#ifdef AX_POWER_SELFTEST_MODE   /* test builds only (-DAX_POWER_SELFTEST_MODE=shutdown|reboot|reboot_counter): powers the guest off, never returns */
	ax_power_selftest();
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
