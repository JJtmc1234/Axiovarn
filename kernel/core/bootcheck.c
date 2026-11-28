/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/core/bootcheck.c - boot-time evidence lines (L06-W13).
 * Read-only: prints what the bootloader handed us (HHDM, RSDP, memory map,
 * firmware type, framebuffer). Does not allocate. */
#include <ax/bootcheck.h>
#include <ax/boot.h>
#include <ax/boot_requests.h>
#include <ax/printk.h>
#ifdef AX_BOOT_TEST
#include <ax/debug_exit.h>
#endif

static const char *firmware_name(void)
{
	struct limine_firmware_type_response *r = limine_firmware_type_request.response;

	if (r == NULL)
		return "UNKNOWN";
	switch (r->firmware_type) {
	case LIMINE_FIRMWARE_TYPE_X86BIOS: return "BIOS";
	case LIMINE_FIRMWARE_TYPE_EFI32:   return "UEFI32";
	case LIMINE_FIRMWARE_TYPE_EFI64:   return "UEFI64";
	default:                           return "UNKNOWN";
	}
}

/* usable counts only AX_MEM_USABLE entries. Bootloader-reclaimable memory is
 * not included, even though it becomes free later. */
static unsigned long long usable_bytes(void)
{
	size_t n = ax_boot_memmap_count();
	unsigned long long usable = 0;

	for (size_t i = 0; i < n; i++) {
		const struct ax_memmap_entry *e = ax_boot_memmap_entry(i);
		if (e != NULL && e->type == AX_MEM_USABLE)
			usable += e->length;
	}
	return usable;
}

#ifdef AX_BOOT_TEST
/* ax_mm_is_ready() is declared in ax/arch.h on branches that have it. Declared weak
 * here so this file also builds on branches without it; a null address means the
 * symbol is not linked. */
extern int ax_mm_is_ready(void) __attribute__((weak));

/* Boot suite, enabled with -DAX_BOOT_TEST=1. Every case reads a real value. */
static unsigned t_pass, t_fail, t_skip;

static void t_result(const char *name, int ok)
{
	if (ok)
		t_pass++;
	else
		t_fail++;
	if (ok)
		printk("AXV-TEST PASS boot.%s\n", name);
	else
		printk("AXV-TEST FAIL boot.%s check_false\n", name);
}

static void t_skip_case(const char *name, const char *why)
{
	t_skip++;
	printk("AXV-TEST SKIP boot.%s %s\n", name, why);
}
#endif

void bootcheck_run(void)
{
	const struct ax_boot_info *bi = ax_boot_info();
	size_t n = ax_boot_memmap_count();

	printk("Axiovarn firmware: %s\n", firmware_name());
	printk("Axiovarn boot: hhdm=0x%llx rsdp=0x%llx\n",
	       (unsigned long long)bi->hhdm_offset,
	       (unsigned long long)bi->rsdp_phys);
	if (n == 0)
		printk("Axiovarn memmap: none\n");
	else
		printk("Axiovarn memmap: %llu entries, usable=%llu MiB\n",
		       (unsigned long long)n, usable_bytes() >> 20);

	/* ax_boot_framebuffer() is NULL for a missing response, no framebuffer or a
	 * non-RGB mode. */
	const struct limine_framebuffer *fb = ax_boot_framebuffer();
	if (fb == NULL)
		printk("Axiovarn fb: none\n");
	else
		printk("Axiovarn fb: %ux%u bpp=%u\n", (unsigned)fb->width,
		       (unsigned)fb->height, (unsigned)fb->bpp);
}

void bootcheck_finish(void)
{
#ifdef AX_BOOT_TEST
	/* Called by kmain after arch_init() and console attach, so mm-dependent cases
	 * can be checked. Emits the whole `boot` suite, then exits QEMU. */
	const struct ax_boot_info *bi = ax_boot_info();
	const struct limine_framebuffer *fb = ax_boot_framebuffer();

	printk("AXV-TEST BEGIN boot\n");
	t_result("firmware_known", firmware_name()[0] != 'U' || firmware_name()[1] != 'N');
	t_result("hhdm_nonzero", bi->hhdm_offset != 0);
	if (bi->rsdp_phys != 0)
		t_result("rsdp_found", 1);
	else
		t_skip_case("rsdp_found", "no_rsdp");
	t_result("memmap_nonempty", ax_boot_memmap_count() > 0);
	t_result("memmap_not_truncated", ax_boot_memmap_dropped() == 0);
	t_result("usable_memory_nonzero", usable_bytes() > 0);
#if defined(AX_ARCH_ENABLE_MM) && !AX_ARCH_ENABLE_MM
	t_skip_case("mm_ready", "AX_ARCH_ENABLE_MM=0");
#else
	/* mm on by default (AX_ARCH_ENABLE_MM unset or nonzero). A missing symbol or a
	 * 0 result is a FAIL, not a skip. */
	t_result("mm_ready", ax_mm_is_ready != NULL && ax_mm_is_ready() == 1);
#endif
	if (fb == NULL)
		t_skip_case("fb_present", "no_framebuffer");
	else
		t_result("fb_present", fb->width != 0 && fb->height != 0 && fb->bpp != 0);
	printk("AXV-TEST END boot pass=%u fail=%u skip=%u\n", t_pass, t_fail, t_skip);
	ax_debug_exit(t_fail == 0 ? AX_EXIT_PASS : AX_EXIT_FAIL);
#endif
}
