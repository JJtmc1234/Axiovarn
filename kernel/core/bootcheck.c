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

#ifdef AX_BOOT_TEST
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
	unsigned long long usable = 0;

	printk("Axiovarn firmware: %s\n", firmware_name());
	printk("Axiovarn boot: hhdm=0x%llx rsdp=0x%llx\n",
	       (unsigned long long)bi->hhdm_offset,
	       (unsigned long long)bi->rsdp_phys);

	for (size_t i = 0; i < n; i++) {
		const struct ax_memmap_entry *e = ax_boot_memmap_entry(i);
		if (e != NULL && e->type == AX_MEM_USABLE)
			usable += e->length;
	}
	/* usable counts only AX_MEM_USABLE entries. Bootloader-reclaimable memory is
	 * not included, even though it becomes free later. */
	if (n == 0)
		printk("Axiovarn memmap: none\n");
	else
		printk("Axiovarn memmap: %llu entries, usable=%llu MiB\n",
		       (unsigned long long)n, usable >> 20);

#ifdef AX_BOOT_TEST
	printk("AXV-TEST BEGIN boot\n");
	t_result("firmware_known", firmware_name()[0] != 'U' || firmware_name()[1] != 'N');
	t_result("hhdm_nonzero", bi->hhdm_offset != 0);
	if (bi->rsdp_phys != 0)
		t_result("rsdp_found", 1);
	else
		t_skip_case("rsdp_found", "no_rsdp");
	t_result("memmap_nonempty", n > 0);
	t_result("memmap_not_truncated", ax_boot_memmap_dropped() == 0);
	t_result("usable_memory_nonzero", usable > 0);
#endif

	/* ax_boot_framebuffer() is NULL for a missing response, no framebuffer or a
	 * non-RGB mode. */
	const struct limine_framebuffer *fb = ax_boot_framebuffer();
	if (fb == NULL) {
		printk("Axiovarn fb: none\n");
#ifdef AX_BOOT_TEST
		t_skip_case("fb_present", "no_framebuffer");
		printk("AXV-TEST END boot pass=%u fail=%u skip=%u\n", t_pass, t_fail, t_skip);
#endif
		return;
	}
	printk("Axiovarn fb: %ux%u bpp=%u\n", (unsigned)fb->width,
	       (unsigned)fb->height, (unsigned)fb->bpp);
#ifdef AX_BOOT_TEST
	t_result("fb_present", fb->width != 0 && fb->height != 0 && fb->bpp != 0);
	printk("AXV-TEST END boot pass=%u fail=%u skip=%u\n", t_pass, t_fail, t_skip);
#endif
}

void bootcheck_finish(void)
{
#ifdef AX_BOOT_TEST
	ax_debug_exit(t_fail == 0 ? AX_EXIT_PASS : AX_EXIT_FAIL);
#endif
}
