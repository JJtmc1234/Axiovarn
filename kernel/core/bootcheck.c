/* kernel/core/bootcheck.c - boot-time check of the Limine framebuffer (L06-W13).
 * Read-only: inspects limine_framebuffer_request (defined in boot.c) and prints
 * one line. Does not allocate. */
#include <ax/bootcheck.h>
#include <ax/limine.h>
#include <ax/printk.h>

extern volatile struct limine_framebuffer_request limine_framebuffer_request;

void bootcheck_run(void)
{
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
