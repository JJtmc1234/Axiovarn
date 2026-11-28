#include <ax/printk.h>
#include <ax/serial.h>
#include <ax/bootcheck.h>

void kmain(void)
{
	serial_init();
	printk("Axiovarn kernel booted\n");
	bootcheck_run();
	for (;;)
		__asm__ volatile("hlt");
}
