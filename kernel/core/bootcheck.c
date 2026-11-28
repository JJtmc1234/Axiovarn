/* kernel/core/bootcheck.c - boot-time evidence lines (L06-W13).
 * Read-only: prints what the bootloader handed us (HHDM, RSDP, memory map,
 * firmware type, framebuffer). Does not allocate. */
#include <ax/bootcheck.h>
#include <ax/boot.h>
#include <ax/limine.h>
#include <ax/printk.h>

extern volatile struct limine_framebuffer_request limine_framebuffer_request;
extern volatile struct limine_firmware_type_request limine_firmware_type_request;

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
	printk("Axiovarn memmap: %llu entries, usable=%llu MiB\n",
	       (unsigned long long)n, usable >> 20);

	struct limine_framebuffer_response *r = limine_framebuffer_request.response;
	if (r == NULL || r->framebuffer_count == 0 || r->framebuffers == NULL ||
	    r->framebuffers[0] == NULL) {
		printk("Axiovarn fb: none\n");
		return;
	}
	struct limine_framebuffer *fb = r->framebuffers[0];
	printk("Axiovarn fb: %ux%u bpp=%u\n", (unsigned)fb->width,
	       (unsigned)fb->height, (unsigned)fb->bpp);
}
