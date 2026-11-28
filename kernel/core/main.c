#include <ax/printk.h>
#include <ax/serial.h>

void kmain(void)
{
	serial_init();
	printk("Axiovarn kernel booted\n");
	for (;;)
		__asm__ volatile("hlt");
}
