/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/random_boot.h - early boot seeding of the kernel RNG. Owner: L16-W03 (T020). */
#ifndef AX_RANDOM_BOOT_H
#define AX_RANDOM_BOOT_H

#include <stdint.h>

/* Call once from kmain() after printk/serial are up and before anything needs
 * random bytes. Initializes the RNG (rng_init), feeds it hardware entropy
 * (entropy_hw_collect) and bootloader-supplied data (ax_boot_info, memory map),
 * and prints one "random: seed_state=<unseeded|weak|seeded> sources=0x<hex>" line (plus a detail line without the state word) with the seed state and which sources
 * worked. Never allocates. A weak or failed seeding is reported, not hidden. */
void random_boot_init(void);

/* What the "random: seed_state=... sources=0x..." line printed (for the boot test). */
unsigned random_boot_printed_state(void);
uint64_t random_boot_printed_mask(void);

#ifdef AX_BOOT_TEST
/* In-kernel RNG selftest, AXV-TEST format. Called at the end of random_boot_init(). */
void random_selftest_run(void);
#endif

#endif
