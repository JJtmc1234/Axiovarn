/* SPDX-License-Identifier: MIT */
/* MOCK memory/printk hooks shared by the ring tests. Not hardware. */
#ifndef AX_TESTS_RING_MEM_H
#define AX_TESTS_RING_MEM_H
#include <stdint.h>
struct rfmem { unsigned allocs, frees; uint32_t last_flags; int fail_after; int force_cross; unsigned live; };
extern struct rfmem rfmem;
void rfmem_reset(void);
unsigned rf_printk_lines_get(void);
#endif
