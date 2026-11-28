/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/regs_layout.h - byte offsets of struct ax_regs, pinned at compile time.
 * L04-W02 (isr.S owner). struct ax_regs (ax/cpu.h, owner W14) is THE interrupt
 * and user frame: isr.S pushes it, SYSCALL entry builds the same frame with
 * vector 0x100, and the context switch code resumes from it. Assembly may use
 * the AX_REGS_* constants; C checks them against the real struct. */
#ifndef AX_REGS_LAYOUT_H
#define AX_REGS_LAYOUT_H

#define AX_REGS_R15         0
#define AX_REGS_R14         8
#define AX_REGS_R13         16
#define AX_REGS_R12         24
#define AX_REGS_R11         32
#define AX_REGS_R10         40
#define AX_REGS_R9          48
#define AX_REGS_R8          56
#define AX_REGS_RBP         64
#define AX_REGS_RDI         72
#define AX_REGS_RSI         80
#define AX_REGS_RDX         88
#define AX_REGS_RCX         96
#define AX_REGS_RBX         104
#define AX_REGS_RAX         112
#define AX_REGS_VECTOR      120
#define AX_REGS_ERROR_CODE  128
#define AX_REGS_RIP         136  /* start of the CPU-pushed iretq frame */
#define AX_REGS_CS          144
#define AX_REGS_RFLAGS      152
#define AX_REGS_RSP         160
#define AX_REGS_SS          168
#define AX_REGS_SIZE        176

#ifndef __ASSEMBLY__
#include <stddef.h>
#include <ax/cpu.h>

_Static_assert(sizeof(struct ax_regs) == AX_REGS_SIZE, "struct ax_regs size changed");
#define AX_REGS_PIN(f, off) \
	_Static_assert(offsetof(struct ax_regs, f) == (off), "struct ax_regs." #f " offset changed")
AX_REGS_PIN(r15, AX_REGS_R15);
AX_REGS_PIN(r14, AX_REGS_R14);
AX_REGS_PIN(r13, AX_REGS_R13);
AX_REGS_PIN(r12, AX_REGS_R12);
AX_REGS_PIN(r11, AX_REGS_R11);
AX_REGS_PIN(r10, AX_REGS_R10);
AX_REGS_PIN(r9, AX_REGS_R9);
AX_REGS_PIN(r8, AX_REGS_R8);
AX_REGS_PIN(rbp, AX_REGS_RBP);
AX_REGS_PIN(rdi, AX_REGS_RDI);
AX_REGS_PIN(rsi, AX_REGS_RSI);
AX_REGS_PIN(rdx, AX_REGS_RDX);
AX_REGS_PIN(rcx, AX_REGS_RCX);
AX_REGS_PIN(rbx, AX_REGS_RBX);
AX_REGS_PIN(rax, AX_REGS_RAX);
AX_REGS_PIN(vector, AX_REGS_VECTOR);
AX_REGS_PIN(error_code, AX_REGS_ERROR_CODE);
AX_REGS_PIN(rip, AX_REGS_RIP);
AX_REGS_PIN(cs, AX_REGS_CS);
AX_REGS_PIN(rflags, AX_REGS_RFLAGS);
AX_REGS_PIN(rsp, AX_REGS_RSP);
AX_REGS_PIN(ss, AX_REGS_SS);
#undef AX_REGS_PIN
#endif

#endif
