/* SPDX-License-Identifier: GPL-3.0-only */
#include <ax/debug_exit.h>

void ax_debug_exit(int code)
{
	__asm__ volatile("outl %0, %1" : : "a"((u32)code), "Nd"((u16)AX_DEBUG_EXIT_PORT));
	for (;;)
		__asm__ volatile("cli; hlt");
}
