/* SPDX-License-Identifier: MIT */
/* Host stand-in for kernel/include/ax/cpu.h: the real one executes privileged instructions. Only what first_user.c needs. */
#ifndef AX_CPU_H
#define AX_CPU_H
static inline void ax_sti(void) { }
#endif
