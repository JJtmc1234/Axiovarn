/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef AX_A64_H
#define AX_A64_H
#include <stdint.h>

void a64_uart_set_base(uint64_t base);
void a64_poweroff(void) __attribute__((noreturn));
void a64_exception(uint64_t idx, uint64_t esr, uint64_t elr, uint64_t far) __attribute__((noreturn));
void a64_fault_brk(void);
void a64_fault_load(uint64_t addr);
void arch_a64_main(const void *dtb, uint64_t entry_el) __attribute__((noreturn));
#endif
