/* SPDX-License-Identifier: MIT */
/* Example: freestanding guest emitting AXV-TEST markers. See docs below. */
#ifdef AXV_EXAMPLE_HOST
#include <stdio.h>
#endif
#include "../include/axv_test.h"

static int add(int a, int b) { return a + b; }

#ifdef AXV_EXAMPLE_HOST
int main(void)
#else
void kmain(void)
#endif
{
    axv_test_ctx t;
    axv_test_begin(&t, "example");
    AXV_CHECK(&t, "add_small", add(2, 2) == 4);
    AXV_CHECK(&t, "add_negative", add(-1, 1) == 0);
    axv_test_skip(&t, "needs_apic", "APIC not implemented yet");
#ifdef AXV_EXAMPLE_PARTIAL
    AXV_TEST_PUTC('o'); AXV_TEST_PUTC('o'); AXV_TEST_PUTC('p'); /* raw partial line */
    axv_test_dirty();
    axv_test_pass(&t, "after_partial");
#endif
#ifdef AXV_EXAMPLE_FAIL
    AXV_CHECK(&t, "deliberate", add(1, 1) == 3);
#endif
    {
        int rc = axv_test_end(&t);
#ifdef AXV_EXAMPLE_HOST
        return rc;
#else
#ifdef AXV_TEST_EXIT
        /* isa-debug-exit at 0xf4: 0x10 -> QEMU exit 33 (ok), 0x11 -> 35 (fail) */
        __asm__ volatile("outb %0, %1" : : "a"((unsigned char)(rc ? 0x11 : 0x10)), "Nd"((unsigned short)0xf4));
#endif
        (void)rc;
        for (;;) __asm__ volatile("hlt");
#endif
    }
}
