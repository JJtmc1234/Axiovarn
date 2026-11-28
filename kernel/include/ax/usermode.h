/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/usermode.h - ring 3 entry and SYSCALL/SYSRET on x86-64 (T008, L05-W12).
 *
 * Depends on <ax/gdt.h> (L04-W01): selector order KCODE 0x08, KDATA 0x10, UDATA 0x1B,
 * UCODE 0x23, which is the order SYSRET needs (STAR[63:48] = 0x13: user base 0x10 WITH RPL 3, see AX_STAR_VALUE).
 * Syscall ABI: Linux x86-64 (nr rax; args rdi rsi rdx r10 r8 r9; result rax; rcx and r11
 * clobbered). Every other register is preserved across SYSCALL. The stub calls
 * ax_syscall_dispatch() from <ax/syscall_dispatch.h> (W10). If W10's dispatcher is not linked,
 * every syscall returns -ENOSYS (-38) instead of failing the link.
 */
#ifndef AX_USERMODE_H
#define AX_USERMODE_H

#include <stddef.h>
#include <stdint.h>
#include <ax/syscall_dispatch.h>

#define AX_USER_RFLAGS     0x202ULL                 /* IF set, DF clear (ELF contract) */
/* The ONLY rflags bits user mode may choose: CF PF AF ZF SF TF DF OF. Everything else (IOPL, NT, RF, VM, AC, VIF, VIP, ID, IF) is
 * forced by the kernel on every return to ring 3. ONE definition: the stub's asm, ax_enter_user_frame and the ax_user_regs path use it. */
/* A non-canonical rip must NEVER reach sysretq or iretq: both fault in RING 0 (measured on AMD/KVM, QEMU: iretq -> kernel #GP, err 0;
 * Intel behaviour of SYSRET: from memory, unverified). The return paths replace it with this canonical address (the last byte of the lower half);
 * the process then faults in ring 3 on the fetch (#PF if unmapped, #GP if the instruction crosses into the hole). */
#define AX_USER_SAFE_RIP 0x00007FFFFFFFFFFFULL
#define AX_USER_RFLAGS_KEEP 0xDD5ULL
#define AX_USER_RFLAGS_SANITISE(f) (((f) & AX_USER_RFLAGS_KEEP) | AX_USER_RFLAGS)
#define AX_SFMASK          0x47700ULL               /* clear IF DF TF NT AC IOPL on SYSCALL entry */
/* STAR[63:48] must be 0x13 (UDATA 0x1b - 8), not 0x10. MEASURED (QEMU/KVM, AMD Threadripper PRO 9965WX): with base 0x10 a
 * user program reads SS = 0x18 after one SYSRET (0x1b after an iretq entry), the next interrupt taken in ring 3 pushes
 * SS = 0x18, and the isr_common iretq takes #GP(0x18). With 0x13 SS = 0x1b. NOT VERIFIED: how Intel or AMD documents the
 * SS RPL on SYSRET (my recollection of the SDM/APM is that Intel ORs in RPL 3 and that AMD does not; from memory, unverified,
 * and no Intel CPU was tested). The value 0x13 is correct either way: SS = 0x13 + 8 = 0x1b and CS = 0x13 + 16 = 0x23. */
#define AX_STAR_VALUE      ((0x13ULL << 48) | (0x08ULL << 32))   /* user base 0x13 (0x10 | RPL 3), kernel CS 0x08 */

/* Per-CPU block reached through GS after SWAPGS. Offsets are used by the asm stub. */
struct ax_usermode_percpu {
	uint64_t kstack_top;   /* gs:0  kernel stack for SYSCALL entry */
	uint64_t user_rsp;     /* gs:8  scratch for the user rsp during entry */
};

/* Program EFER.SCE, STAR, LSTAR, SFMASK, GS bases. Call once on the BSP after ax_gdt_init(),
 * interrupts off. kstack_top must be 16 byte aligned. */
void ax_usermode_init(uint64_t kstack_top);

/* Kernel stack for ring 3 -> ring 0 entry (both SYSCALL and interrupts via TSS.RSP0).
 * Call on every context switch to a user thread. */
void ax_usermode_set_kstack(uint64_t kstack_top);

/* Optional test hook. When set it takes precedence over ax_syscall_dispatch; when unset and W10's
 * dispatcher is not linked, syscalls return -ENOSYS. */
void ax_usermode_set_dispatch_hook(ax_sysret_t (*fn)(ax_syscall_frame_t *));

/* Drop to ring 3 with iretq: rip=entry, rsp=user_sp, RFLAGS=AX_USER_RFLAGS, rdx=0 and every
 * other general register zero, CS/SS = user selectors. Never returns. The caller must already

 * Contract with the ELF loader (W13): entry = res->entry, user_sp = res->sp (16 byte aligned, points at argc).
 * The caller must already be running on an address space where entry and user_sp are mapped user-accessible. */
void ax_enter_user(uint64_t entry, uint64_t user_sp) __attribute__((noreturn));

/* Resume user mode from a saved syscall frame, for fork/clone children (W11): rax = 0, rdi/rsi/rdx/r10/r8/r9
 * and rbx/rbp/r12-r15 from the frame, rip = f->user_ip, rflags = f->user_flags (IF forced on, privileged bits
 * masked), rsp = sp (the child's stack, or the parent's user_sp). Never returns. May be called from any
 * kernel context; it sets the GS bases itself and returns by SYSRET (iretq if rip is non-canonical). */
void ax_enter_user_frame(const ax_syscall_frame_t *f, uint64_t sp) __attribute__((noreturn));

/* ---- Initial user stack image: SELFTEST ONLY ----
 * The single builder used by execve is W13's ax_exec_build_stack (full auxv incl. AT_SECURE and
 * AT_EXECFN). This one exists only for the selftest and its host test; do not call it from exec.
 * (pure function, host testable)
 * Builds the System V initial stack (docs/ELF-USERSPACE-CONTRACT.md section 3) into a kernel-visible
 * window `win` of `win_size` bytes that corresponds to user addresses [user_top - win_size, user_top).
 * user_top must be 16 byte aligned. auxv entries are {type,value} pairs; AT_RANDOM and AT_NULL
 * are appended by this function (random16 supplies the 16 bytes). Returns 0 and the initial user rsp
 * (16 byte aligned, points at argc), or -1 if it does not fit / bad arguments. */
struct ax_auxv { uint64_t type, val; };
int ax_user_stack_build(uint8_t *win, size_t win_size, uint64_t user_top,
                        const char *const *argv, const char *const *envp,
                        const struct ax_auxv *auxv, size_t nauxv,
                        const uint8_t random16[16], uint64_t *user_sp_out);

#define AX_AT_NULL   0
#define AX_AT_RANDOM 25

#endif
