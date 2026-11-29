/* SPDX-License-Identifier: MIT */
#include <stdint.h>
struct ax_regs;
int ax_exception_user_fault_hook(struct ax_regs *f, uint64_t v, uint64_t e, uint64_t c) { (void)f; (void)v; (void)e; (void)c; return 42; }
