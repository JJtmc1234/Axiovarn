/* SPDX-License-Identifier: GPL-3.0-only */
/* Test-build shutdown backend. Compiled to nothing unless AX_TEST_BUILD is defined, so a normal
 * kernel can never exit QEMU through the debug port by accident. In a test build, reboot(POWER_OFF/HALT/
 * RESTART, ..., status) ends the QEMU run: status 0 -> isa-debug-exit 0x10 (QEMU exit 33), else 0x11 (35).
 * The device is `-device isa-debug-exit,iobase=0xf4,iosize=0x04` (scripts/run-qemu.sh adds it). */
#include <ax/syscall_dispatch.h>

#if defined(AX_TEST_BUILD) && defined(__x86_64__)
int64_t ax_test_shutdown(int how, int status)
{
    (void)how;
    __asm__ volatile("outb %0, %1" : : "a"((uint8_t)ax_test_debug_exit_value(status)), "Nd"((uint16_t)0xf4));
    for (;;) __asm__ volatile("cli; hlt");
}
#endif
