/* SPDX-License-Identifier: GPL-3.0-only */
/* Ring 3 entry and SYSCALL/SYSRET (T008, L05-W12). See <ax/usermode.h>.
 * GDT/TSS belong to L04 (ax/gdt.h); this file only programs MSRs, the entry stub and iretq. */
#include <ax/usermode.h>
#include <ax/gdt.h>

#define MSR_EFER          0xC0000080u
#define MSR_STAR          0xC0000081u
#define MSR_LSTAR         0xC0000082u
#define MSR_SFMASK        0xC0000084u
#define MSR_GS_BASE       0xC0000101u
#define MSR_KERNEL_GS_BASE 0xC0000102u
#define EFER_SCE          1u

/* The asm stub below hardcodes these offsets (W10 owns the struct, we change both together). */
_Static_assert(sizeof(ax_syscall_frame_t) == 128, "stub frame size");
_Static_assert(offsetof(ax_syscall_frame_t, arg) == 8 && offsetof(ax_syscall_frame_t, user_ip) == 56 &&
               offsetof(ax_syscall_frame_t, user_sp) == 64 && offsetof(ax_syscall_frame_t, user_flags) == 72 &&
               offsetof(ax_syscall_frame_t, rbx) == 80 && offsetof(ax_syscall_frame_t, r15) == 120,
               "stub frame offsets");

/* Interrupts must be off for the whole exit path (user rsp is loaded and GS swapped before SYSRET/IRETQ): an interrupt
 * taken there would run with the user stack or the user GS. SFMASK clears IF on entry, but a handler may have
 * enabled it (a blocking syscall), so the stub cli's right after the dispatch call. AX_USERMODE_TEST_NO_CLI removes it,
 * for the negative control in tests/qemu/usermode-int.sh only. */
#ifdef AX_USERMODE_TEST_NO_CLI
#define AXU_CLI ""
#else
#define AXU_CLI "cli\n\t"
#endif

/* The two cli's at the top of ax_enter_user and ax_enter_user_frame. Only the one in ax_enter_user_frame is tested (its SYSRET
 * branch loads the user rsp: an interrupt there runs on the user stack; tests/qemu/usermode-int.sh phase 3 single-steps it
 * with IF=1 at the call, --negative-nocli-enter removes it and must fail). The one in ax_enter_user is DEFENSIVE, UNVERIFIED
 * BY ANY TEST: I know of no observable hazard (the default GS convention does not need the kernel GS there). The flag removes
 * both, for that negative control only. */
#ifdef AX_USERMODE_TEST_NO_ENTER_CLI
#define AXU_ENTER_CLI() ((void)0)
#else
#define AXU_ENTER_CLI() __asm__ volatile("cli" : : : "memory")
#endif

static struct ax_usermode_percpu percpu;
static ax_sysret_t (*dispatch_hook)(ax_syscall_frame_t *);

/* Weak so the kernel links before W10's dispatcher exists. */
extern ax_sysret_t ax_syscall_dispatch(ax_syscall_frame_t *f) __attribute__((weak));

static inline void wrmsr(uint32_t msr, uint64_t v)
{
	__asm__ volatile("wrmsr" : : "c"(msr), "a"((uint32_t)v), "d"((uint32_t)(v >> 32)) : "memory");
}
static inline uint64_t rdmsr(uint32_t msr)
{
	uint32_t lo, hi;
	__asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
	return ((uint64_t)hi << 32) | lo;
}

/* Called from the asm stub with the saved frame on the kernel stack. */
__attribute__((used)) ax_sysret_t ax_syscall_entry_c(ax_syscall_frame_t *f)
{
	if (dispatch_hook)              /* an explicitly installed hook (tests) wins */
		return dispatch_hook(f);
	if (ax_syscall_dispatch)
		return ax_syscall_dispatch(f);
	return -38; /* -ENOSYS */
}

void ax_usermode_set_dispatch_hook(ax_sysret_t (*fn)(ax_syscall_frame_t *)) { dispatch_hook = fn; }

/* TEST-ONLY knobs in this file's asm (all OFF by default; the default object is the evidence: its .text/.rodata/.data hash is identical with
 * every knob undefined by construction, because each is an #ifndef/#ifdef around the removed instruction):
 *   AX_USERMODE_TEST_NO_CLI, _NO_ENTER_CLI           remove an interrupt-window cli (tests/qemu/usermode-int.sh --negative-nocli*)
 *   AX_USERMODE_TEST_NO_SANITISE_RFLAGS              remove the rflags mask on both return paths (--negative-norflags)
 *   AX_USERMODE_TEST_NO_CANON_GUARD                  remove the SYSRET-path canonical-rip check (--negative-nocanon, WEAK on AMD: SYSRET then
 *                                                    faults in ring 3, so it only proves the guard is present)
 *   AX_USERMODE_TEST_NO_SAFE_RIP                     keep the check but not the safe-rip substitution on the IRETQ slow path: iretq to a
 *                                                    non-canonical rip then faults in RING 0 (--negative-nosaferip, reproduces the kernel #GP) */
/* Frame layout on the kernel stack (matches ax_syscall_frame_t, 16 qwords = 128 bytes):
 *   0 nr  8 rdi  16 rsi  24 rdx  32 r10  40 r8  48 r9  56 user rip  64 user rsp  72 user rflags
 *  80 rbx 88 rbp 96 r12 104 r13 112 r14 120 r15
 * Pushed r15 first and nr last, so the lowest address (frame base) is nr. */
__attribute__((naked, used)) static void syscall_entry(void)
{
	__asm__ volatile(
		"swapgs\n\t"
		"movq %%rsp, %%gs:8\n\t"
		"movq %%gs:0, %%rsp\n\t"
		"pushq %%r15\n\t" "pushq %%r14\n\t" "pushq %%r13\n\t"
		"pushq %%r12\n\t" "pushq %%rbp\n\t" "pushq %%rbx\n\t"
		"pushq %%r11\n\t"            /* user rflags */
		"pushq %%gs:8\n\t"           /* user rsp */
		"pushq %%rcx\n\t"            /* user rip */
		"pushq %%r9\n\t"
		"pushq %%r8\n\t"
		"pushq %%r10\n\t"
		"pushq %%rdx\n\t"
		"pushq %%rsi\n\t"
		"pushq %%rdi\n\t"
		"pushq %%rax\n\t"            /* nr */
		"movq %%rsp, %%rdi\n\t"
		"cld\n\t"
		"call ax_syscall_entry_c\n\t"
		AXU_CLI
		"movq 80(%%rsp), %%rbx\n\t"  /* callee-saved come back from the frame (fork child, execve) */
		"movq 88(%%rsp), %%rbp\n\t"
		"movq 96(%%rsp), %%r12\n\t"
		"movq 104(%%rsp), %%r13\n\t"
		"movq 112(%%rsp), %%r14\n\t"
		"movq 120(%%rsp), %%r15\n\t"
		"movq 56(%%rsp), %%rcx\n\t"
#ifndef AX_USERMODE_TEST_NO_CANON_GUARD
		"movq %%rcx, %%r11\n\t"
		"shrq $47, %%r11\n\t"        /* non-canonical rip: SYSRET would fault in ring 0 (Intel: from memory, unverified) */
		"jnz 1f\n\t"
#endif
		"movq 8(%%rsp), %%rdi\n\t"
		"movq 16(%%rsp), %%rsi\n\t"
		"movq 24(%%rsp), %%rdx\n\t"
		"movq 32(%%rsp), %%r10\n\t"
		"movq 40(%%rsp), %%r8\n\t"
		"movq 48(%%rsp), %%r9\n\t"
		"movq 72(%%rsp), %%r11\n\t"
#ifndef AX_USERMODE_TEST_NO_SANITISE_RFLAGS
		"andq %2, %%r11\n\t"        /* sanitise: user may only choose AX_USER_RFLAGS_KEEP, IF forced, bit 1 set */
		"orq %3, %%r11\n\t"
#endif
		"movq 64(%%rsp), %%rsp\n\t"
		"swapgs\n\t"
		"sysretq\n"
		"1:\n\t"                      /* slow path (non-canonical rip): iretq would fault in RING 0, so use a safe canonical rip instead */
#ifndef AX_USERMODE_TEST_NO_SAFE_RIP
		"movabsq %4, %%rcx\n\t"
#endif
		"movq 8(%%rsp), %%rdi\n\t"
		"movq 16(%%rsp), %%rsi\n\t"
		"movq 24(%%rsp), %%rdx\n\t"
		"movq 32(%%rsp), %%r10\n\t"
		"movq 40(%%rsp), %%r8\n\t"
		"movq 48(%%rsp), %%r9\n\t"
		"movq 72(%%rsp), %%r11\n\t"
#ifndef AX_USERMODE_TEST_NO_SANITISE_RFLAGS
		"andq %2, %%r11\n\t"        /* sanitise: user may only choose AX_USER_RFLAGS_KEEP, IF forced, bit 1 set */
		"orq %3, %%r11\n\t"
#endif
		"pushq %0\n\t"               /* ss */
		"pushq 64+8(%%rsp)\n\t"      /* user rsp (frame shifted by the push) */
		"pushq %%r11\n\t"            /* rflags */
		"pushq %1\n\t"               /* cs */
		"pushq %%rcx\n\t"            /* rip */
		"swapgs\n\t"
		"iretq\n\t"
		:
		: "i"((uint64_t)AX_SEL_UDATA), "i"((uint64_t)AX_SEL_UCODE), "i"((uint64_t)AX_USER_RFLAGS_KEEP), "i"((uint64_t)AX_USER_RFLAGS), "i"((uint64_t)AX_USER_SAFE_RIP));
}

void ax_usermode_set_kstack(uint64_t top)
{
	percpu.kstack_top = top;
	ax_gdt_set_rsp0(top);
}

void ax_usermode_init(uint64_t kstack_top)
{
	wrmsr(MSR_EFER, rdmsr(MSR_EFER) | EFER_SCE);
	wrmsr(MSR_STAR, AX_STAR_VALUE);
	wrmsr(MSR_LSTAR, (uint64_t)(uintptr_t)syscall_entry);
	wrmsr(MSR_SFMASK, AX_SFMASK);
	wrmsr(MSR_GS_BASE, 0);                                  /* user-visible GS value */
	wrmsr(MSR_KERNEL_GS_BASE, (uint64_t)(uintptr_t)&percpu); /* swapped in by SWAPGS */
	ax_usermode_set_kstack(kstack_top);
}

void ax_enter_user(uint64_t entry, uint64_t user_sp)
{
	AXU_ENTER_CLI();   /* defensive, UNVERIFIED by any test (see AXU_ENTER_CLI) */
	if (entry >> 47) entry = AX_USER_SAFE_RIP;   /* never iretq to a non-canonical rip: that faults in ring 0 */
	wrmsr(MSR_GS_BASE, 0);
	wrmsr(MSR_KERNEL_GS_BASE, (uint64_t)(uintptr_t)&percpu);
	__asm__ volatile(
		"pushq %0\n\t"
		"pushq %1\n\t"
		"pushq %2\n\t"
		"pushq %3\n\t"
		"pushq %4\n\t"
		"xorl %%eax, %%eax\n\t" "xorl %%ebx, %%ebx\n\t" "xorl %%ecx, %%ecx\n\t"
		"xorl %%edx, %%edx\n\t" "xorl %%esi, %%esi\n\t" "xorl %%edi, %%edi\n\t"
		"xorl %%ebp, %%ebp\n\t"
		"xorl %%r8d, %%r8d\n\t" "xorl %%r9d, %%r9d\n\t" "xorl %%r10d, %%r10d\n\t"
		"xorl %%r11d, %%r11d\n\t" "xorl %%r12d, %%r12d\n\t" "xorl %%r13d, %%r13d\n\t"
		"xorl %%r14d, %%r14d\n\t" "xorl %%r15d, %%r15d\n\t"
		"iretq\n\t"
		:
		: "r"((uint64_t)AX_SEL_UDATA), "r"(user_sp), "r"(AX_USER_RFLAGS),
		  "r"((uint64_t)AX_SEL_UCODE), "r"(entry)
		: "memory");
	__builtin_unreachable();
}

/* Resume user mode from a saved syscall frame (fork/clone child): every register from the frame,
 * rax = 0, rcx = f->user_ip, r11 = sanitized f->user_flags, rsp = sp. We may be in any kernel
 * context, so first put GS in the "returning to user" state explicitly (user GS base 0, kernel GS
 * base = percpu, no swapgs afterwards), exactly as ax_enter_user() does. */
void ax_enter_user_frame(const ax_syscall_frame_t *f, uint64_t sp)
{
	AXU_ENTER_CLI();   /* the SYSRET path loads the user rsp: never with the caller's IF (tested: usermode-int phase 3) */
	wrmsr(MSR_GS_BASE, 0);
	wrmsr(MSR_KERNEL_GS_BASE, (uint64_t)(uintptr_t)&percpu);
	uint64_t flags = AX_USER_RFLAGS_SANITISE(f->user_flags);   /* CF PF AF ZF SF TF DF OF only, IF forced */
	register uint64_t rflags __asm__("r11") = flags;
	if (f->user_ip >> 47) {
		/* Non-canonical rip: iretq would fault in RING 0, so resume at a safe canonical rip; the process faults in ring 3. */
		__asm__ volatile(
			"pushq %[ss]\n\t" "pushq %[sp]\n\t" "pushq %%r11\n\t" "pushq %[cs]\n\t" "pushq %[rip]\n\t"
			"movq 16(%%rdi), %%rsi\n\t" "movq 24(%%rdi), %%rdx\n\t" "movq 32(%%rdi), %%r10\n\t"
			"movq 40(%%rdi), %%r8\n\t" "movq 48(%%rdi), %%r9\n\t"
			"movq 80(%%rdi), %%rbx\n\t" "movq 88(%%rdi), %%rbp\n\t" "movq 96(%%rdi), %%r12\n\t"
			"movq 104(%%rdi), %%r13\n\t" "movq 112(%%rdi), %%r14\n\t" "movq 120(%%rdi), %%r15\n\t"
			"movq 8(%%rdi), %%rdi\n\t"
			"xorl %%eax, %%eax\n\t" "xorl %%ecx, %%ecx\n\t"
			"iretq\n\t"
			: : "D"(f), "r"(rflags), [ss] "r"((uint64_t)AX_SEL_UDATA), [sp] "r"(sp), [cs] "r"((uint64_t)AX_SEL_UCODE), [rip] "r"((uint64_t)AX_USER_SAFE_RIP)
			: "memory");
	} else {
		/* rax carries sp until the end so rsp can be loaded last with no free register. */
		__asm__ volatile(
			"movq 16(%%rdi), %%rsi\n\t" "movq 24(%%rdi), %%rdx\n\t" "movq 32(%%rdi), %%r10\n\t"
			"movq 40(%%rdi), %%r8\n\t" "movq 48(%%rdi), %%r9\n\t"
			"movq 80(%%rdi), %%rbx\n\t" "movq 88(%%rdi), %%rbp\n\t" "movq 96(%%rdi), %%r12\n\t"
			"movq 104(%%rdi), %%r13\n\t" "movq 112(%%rdi), %%r14\n\t" "movq 120(%%rdi), %%r15\n\t"
			"movq 56(%%rdi), %%rcx\n\t"
			"movq 8(%%rdi), %%rdi\n\t"
			"movq %%rax, %%rsp\n\t"
			"xorl %%eax, %%eax\n\t"
			"sysretq\n\t"
			: : "D"(f), "r"(rflags), "a"(sp) : "memory");
	}
	__builtin_unreachable();
}
