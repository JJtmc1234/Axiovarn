/* SPDX-License-Identifier: MIT */
#include <string.h>
#include "axtest.h"
struct axt_state axt;
/* Usage: host-tests [gdt|idt|madt|irq|ioapic ...]   (no argument runs all five) */
int main(int argc, char **argv)
{
    int fail = 0, all = argc < 2;
    for (int i = 1; i < argc; i++)
        if (strcmp(argv[i], "gdt") && strcmp(argv[i], "idt") && strcmp(argv[i], "madt") && strcmp(argv[i], "irq") && strcmp(argv[i], "ioapic")) {
            fprintf(stderr, "unknown suite %s\n", argv[i]);
            return 2;
        }
#define WANT(n) (all || ({ int w = 0; for (int i = 1; i < argc; i++) w |= !strcmp(argv[i], n); w; }))
    if (WANT("gdt"))  fail += run_gdt();
    if (WANT("idt"))  fail += run_idt();
    if (WANT("madt")) fail += run_madt();
    if (WANT("irq"))  fail += run_irq();
    if (WANT("ioapic")) fail += run_ioapic();
    return fail ? 1 : 0;
}
