/* SPDX-License-Identifier: MIT */
/* QEMU selftest: ring 3 -> SYSCALL -> real ax_syscall_dispatch -> real handlers (T008, L05-W10).
 *
 * SCAFFOLDING until T005 (paging) and a fault-fixup user copy exist:
 *  - builds one private PML4 with a user code page and a user stack page (pattern from W12's usermode_selftest.c);
 *  - arch_copy_* are the REAL ax_arch_copy_from/to_user (rep movsb + AX_FIXUP_ENTRY, kernel/arch/x86_64/usercopy_arch.c) and
 *    main.c installs the real IDT/exceptions, so an in-range unmapped pointer (0x600000 below) faults inside the copy and the
 *    fixup returns -EFAULT, and a pointer the shared range predicate rejects (8) never reaches the copy. (Before: a plain byte
 *    loop with NO fixup, which triple-faulted on ptr 8 because the old predicate accepted it; see docs/SYSCALL-KERNEL.md.)
 *    -DAX_NEG_FIXUP swaps in a copy WITHOUT a fixup entry: the guest then really faults in ring 0 and must FAIL (exit 35) by name;
 *  - the backend is a stub: getpid returns a constant 1, write goes to the serial console, exit ends QEMU.
 * Needs W12's ax/usermode.h + usermode.c and L04-W01's ax/gdt.h (not on main yet). Build: run.sh. */
#include <ax/usermode.h>
#include <ax/arch_user.h>
#include <ax/exception.h>
#include <ax/fixup.h>
#include <ax/syscall_dispatch.h>
#include <ax/printk.h>
#include <ax/gdt.h>
#include <ax/limine.h>
#ifdef AX_RNG_BOOT_INIT
#include <ax/random_boot.h>
#endif
#ifdef AX_SYSCALL_BOOT
#include <ax/syscall_boot.h>   /* the REAL boot ops table (kernel/syscall/boot_ops.c) is what ring 3 hits */
#endif
#include <ax/random.h>   /* real ax_rng_getrandom (kernel/core/random.c, L16 T020) */
#ifdef AX_GUEST_EXIT_CODE   /* boot guest only: pass-path verdict N (default 0), ended by exit_group when AX_GUEST_EXIT_GROUP */
#define AX_STR2(x) #x
#define AX_STR(x) AX_STR2(x)
#define BOOT_PASS_VERDICT "\tmovl $" AX_STR(AX_GUEST_EXIT_CODE) ", %r10d\n"
#else
#define BOOT_PASS_VERDICT "\txorl %r10d, %r10d\n"
#endif
#ifdef AX_GUEST_EXIT_GROUP   /* T043: end through exit_group(verdict) -> boot-only exit slot -> test shutdown, not reboot(2) */
#define BOOT_END_INSN "\tmovl %r10d, %edi\n\tmovl $231, %eax\n\tsyscall\n"
#else
#define BOOT_END_INSN "\tmovl $169, %eax\n\tmovl $0xfee1dead, %edi\n\tmovl $672274793, %esi\n\tmovl $0x4321fedc, %edx\n\tsyscall\n"
#endif
#ifdef AX_NEG_VERDICT
#define VERDICT_INSN "\tmovl $1, %r10d\n"   /* mutation: guest reports failure through reboot(2) */
#else
#define VERDICT_INSN "\txorl %r10d, %r10d\n"
#endif

extern volatile struct limine_hhdm_request limine_hhdm_request;

#define PG_P 1ULL
#define PG_W 2ULL
#define PG_U 4ULL
#define PG_NX (1ULL << 63)
#define UCODE_VA  0x400000ULL
#define USTACK_VA 0x401000ULL

static uint64_t pml4[512] __attribute__((aligned(4096)));
static uint64_t pdpt[512] __attribute__((aligned(4096)));
static uint64_t pd[512] __attribute__((aligned(4096)));
static uint64_t pt[512] __attribute__((aligned(4096)));
static uint8_t ucode_page[4096] __attribute__((aligned(4096)));
static uint8_t ustack_page[4096] __attribute__((aligned(4096)));
static uint8_t kstack[16384] __attribute__((aligned(16)));


#ifdef AX_SYSCALL_BOOT
/* User program for the REAL boot table (no proc/vfs/mm backends, so no fork/exit: it ends through reboot(2) -> the
 * test-build shutdown slot). Check N failing -> "AXV-TEST FAIL ... check=N" on the console and reboot verdict N (QEMU rc 35). */
__asm__(
	".pushsection .rodata\n"
	".global ax_sc_start\n.global ax_sc_end\n"
	"ax_sc_start:\n"
	"	subq $32, %rsp\n"
	"	movq $0, (%rsp)\n	movq $0, 8(%rsp)\n"
	"	movl $318, %eax\n"                /* 1: getrandom(buf, 16, GRND_INSECURE) -> 16 (unseeded: NOT secure bytes) */
	"	movq %rsp, %rdi\n	movl $16, %esi\n	movl $4, %edx\n"
	"	syscall\n"
	"	cmpq $16, %rax\n"
	"	movl $1, %ebx\n	jne fail\n"
	"	movq (%rsp), %rcx\n	orq 8(%rsp), %rcx\n"   /* 2: not all zero */
	"	movl $2, %ebx\n	jz fail\n"
	"	movl $318, %eax\n"                /* 3: GRND_RANDOM|GRND_INSECURE -> -EINVAL */
	"	movq %rsp, %rdi\n	movl $16, %esi\n	movl $6, %edx\n"
	"	syscall\n"
	"	cmpq $-22, %rax\n"
	"	movl $3, %ebx\n	jne fail\n"
	"	movl $318, %eax\n"                /* 4: GRND_NONBLOCK -> 16 if seeded, -EAGAIN if not; reported on the console */
	"	movq %rsp, %rdi\n	movl $16, %esi\n	movl $1, %edx\n"
	"	syscall\n"
	"	cmpq $16, %rax\n	je 5f\n"
	"	cmpq $-11, %rax\n"
	"	movl $4, %ebx\n	jne fail\n"
	"	leaq rng_unseeded(%rip), %rsi\n	movl $(rng_unseeded_end - rng_unseeded), %edx\n	jmp 6f\n"
	"5:	leaq rng_seeded(%rip), %rsi\n	movl $(rng_seeded_end - rng_seeded), %edx\n"
	"6:	movl $1, %eax\n	movl $1, %edi\n	syscall\n"
	"	cmpq $-1, %rax\n"                 /* the console write must have succeeded (returns the length, >0) */
	"	movl $5, %ebx\n	jle fail\n"
	"	movl $39, %eax\n"                 /* 6: getpid -> -ENOSYS (no process backend in main) */
	"	syscall\n"
	"	cmpq $-38, %rax\n"
	"	movl $6, %ebx\n	jne fail\n"
	"	movl $1, %eax\n"                  /* 7: write(7, ...) -> -EBADF */
	"	movl $7, %edi\n	leaq okmsg(%rip), %rsi\n	movl $(okmsg_end - okmsg), %edx\n"
	"	syscall\n"
	"	cmpq $-9, %rax\n"
	"	movl $7, %ebx\n	jne fail\n"
	"	movl $1, %eax\n"                  /* PASS line on the real console */
	"	movl $1, %edi\n	leaq okmsg(%rip), %rsi\n	movl $(okmsg_end - okmsg), %edx\n"
	"	syscall\n"
	BOOT_PASS_VERDICT
	"	jmp bye\n"
	"fail:	movl $1, %eax\n"
	"	movl $1, %edi\n	leaq badmsg(%rip), %rsi\n	movl $(badmsg_end - badmsg), %edx\n"
	"	syscall\n"
	"	movl %ebx, %r10d\n"               /* verdict = number of the failed check */
	"bye:\n"
	BOOT_END_INSN
	"	ud2\n"
	"okmsg:	.ascii \"AXV-TEST PASS syscall.boot_ops_ring3\\n\"\n"
	"okmsg_end:\n"
	"badmsg:	.ascii \"AXV-TEST FAIL syscall.boot_ops_ring3 (a check failed: see QEMU rc 35)\\n\"\n"
	"badmsg_end:\n"
	"rng_unseeded:	.ascii \"getrandom(NONBLOCK): -EAGAIN, RNG unseeded\\n\"\n"
	"rng_unseeded_end:\n"
	"rng_seeded:	.ascii \"getrandom(NONBLOCK): 16 bytes, RNG seeded\\n\"\n"
	"rng_seeded_end:\n"
	"ax_sc_end:\n"
	".popsection\n");
#else
/* User program. Exit status 0 = every check passed, N = check N failed. */
__asm__(
	".pushsection .rodata\n"
	".global ax_sc_start\n.global ax_sc_end\n"
	"ax_sc_start:\n"
	"	movq $0x1234, %r8\n"
	"	movq $0x5678, %r9\n"
	"	movl $39, %eax\n"                /* getpid -> 1 */
	"	syscall\n"
	"	cmpq $1, %rax\n"
	"	movl $1, %edi\n	jne fail\n"
	"	cmpq $0x1234, %r8\n"             /* callee must preserve r8/r9 */
	"	movl $2, %edi\n	jne fail\n"
	"	cmpq $0x5678, %r9\n"
	"	movl $2, %edi\n	jne fail\n"
	"	movl $1, %eax\n"                 /* write(1, msg, len) -> len */
	"	movl $1, %edi\n"
	"	leaq msg(%rip), %rsi\n"
	"	movl $(msg_end - msg), %edx\n"
	"	syscall\n"
	"	cmpq $(msg_end - msg), %rax\n"
	"	movl $3, %edi\n	jne fail\n"
	"	movl $1, %eax\n"                 /* write(7, ...) -> -EBADF */
	"	movl $7, %edi\n"
	"	leaq msg(%rip), %rsi\n"
	"	movl $(msg_end - msg), %edx\n"
	"	syscall\n"
	"	cmpq $-9, %rax\n"
	"	movl $4, %edi\n	jne fail\n"
	"	movl $1, %eax\n"                 /* write(1, kernel pointer, 1) -> -EFAULT */
	"	movl $1, %edi\n"
	"	movabsq $0xFFFF800000000000, %rsi\n"
	"	movl $1, %edx\n"
	"	syscall\n"
	"	cmpq $-14, %rax\n"
	"	movl $5, %edi\n	jne fail\n"
	"	movl $1, %eax\n"                 /* write(1, wrapping range) -> -EFAULT */
	"	movl $1, %edi\n"
	"	movabsq $0x00007FFFFFFFFFFF, %rsi\n"
	"	movl $2, %edx\n"
	"	syscall\n"
	"	cmpq $-14, %rax\n"
	"	movl $6, %edi\n	jne fail\n"
	"	movl $999, %eax\n"               /* unassigned number -> -ENOSYS */
	"	syscall\n"
	"	cmpq $-38, %rax\n"
	"	movl $7, %edi\n	jne fail\n"
	"	movabsq $0x100000027, %rax\n"    /* 64-bit nr that narrows to getpid (39): must be ENOSYS */
	"	syscall\n"
	"	cmpq $-38, %rax\n"
	"	movl $8, %edi\n	jne fail\n"
	"	subq $128, %rsp\n"               /* writev(1, iov[3], 3): msg, zero-length (bad base), msg2 */
	"	leaq msg(%rip), %rax\n"
	"	movq %rax, 0(%rsp)\n"
	"	movq $(msg_end - msg), 8(%rsp)\n"
	"	movq $0x1000, 16(%rsp)\n"        /* zero length entry: base is garbage, must be skipped */
	"	movq $0, 24(%rsp)\n"
	"	leaq msg2(%rip), %rax\n"
	"	movq %rax, 32(%rsp)\n"
	"	movq $(msg2_end - msg2), 40(%rsp)\n"
	"	movl $20, %eax\n"
	"	movl $1, %edi\n"
	"	movq %rsp, %rsi\n"
	"	movl $3, %edx\n"
	"	syscall\n"
	"	cmpq $((msg_end - msg) + (msg2_end - msg2)), %rax\n"
	"	movl $9, %edi\n	jne fail\n"
	"	movl $20, %eax\n"                 /* writev with 1025 iovecs -> -EINVAL */
	"	movl $1, %edi\n"
	"	movq %rsp, %rsi\n"
	"	movl $1025, %edx\n"
	"	syscall\n"
	"	cmpq $-22, %rax\n"
	"	movl $10, %edi\n	jne fail\n"
	"	movl $16, %eax\n"                 /* isatty probe: ioctl(1, TCGETS, buf) -> 0 with ICANON set */
	"	movl $1, %edi\n"
	"	movl $0x5401, %esi\n"
	"	leaq 64(%rsp), %rdx\n"
	"	syscall\n"
	"	testq %rax, %rax\n"
	"	movl $11, %edi\n	jne fail\n"
	"	testb $2, 76(%rsp)\n"            /* c_lflag byte 0 at offset 12: ICANON */
	"	movl $11, %edi\n	je fail\n"
	"	movl $16, %eax\n"                 /* ioctl(5, TCGETS, buf) -> -EBADF (no fd table: fd 5 is not open) */
	"	movl $5, %edi\n"
	"	movl $0x5401, %esi\n"
	"	leaq 64(%rsp), %rdx\n"
	"	syscall\n"
	"	cmpq $-9, %rax\n"
	"	movl $12, %edi\n	jne fail\n"
	"	movl $62, %eax\n"                /* kill(1234, 10) -> 0: the fake backend checks the exact ids; nothing is delivered */
	"	movl $1234, %edi\n	movl $10, %esi\n"
	"	syscall\n"
	"	testq %rax, %rax\n"
	"	movl $40, %edi\n	jne fail\n"
	"	movl $62, %eax\n"                /* kill(1234, 65) -> -EINVAL from the dispatcher, before the backend */
	"	movl $1234, %edi\n	movl $65, %esi\n"
	"	syscall\n"
	"	cmpq $-22, %rax\n"
	"	movl $41, %edi\n	jne fail\n"
	"	movl $111, %eax\n"               /* getpgrp() -> 4242, the fake backend marker */
	"	syscall\n"
	"	cmpq $4242, %rax\n"
	"	movl $42, %edi\n	jne fail\n"
	"	movl $121, %eax\n"               /* getpgid(-1) -> -ESRCH from the dispatcher */
	"	movq $-1, %rdi\n"
	"	syscall\n"
	"	cmpq $-3, %rax\n"
	"	movl $43, %edi\n	jne fail\n"
	"	movl $130, %eax\n"               /* rt_sigsuspend(kernel-half pointer, size 8) -> -EFAULT from the range check; never blocks */
	"	movabsq $0xFFFF800000000000, %rdi\n	movl $8, %esi\n"
	"	syscall\n"
	"	cmpq $-14, %rax\n"
	"	movl $44, %edi\n	jne fail\n"
	"	movl $130, %eax\n"               /* rt_sigsuspend(ptr 8, size 8): rejected by the range predicate, copy never entered -> -EFAULT */
	"	movl $8, %edi\n	movl $8, %esi\n"
	"	syscall\n"
	"	cmpq $-14, %rax\n"
	"	movl $45, %edi\n	jne fail\n"
	"	movl $130, %eax\n"               /* rt_sigsuspend(0x600000, 8): in range, unmapped -> real fault inside ax_arch_copy_from_user, fixup -> -EFAULT */
	"	movl $0x600000, %edi\n	movl $8, %esi\n"
	"	syscall\n"
	"	cmpq $-14, %rax\n"
	"	movl $46, %edi\n	jne fail\n"
	"	movl $1, %eax\n"                 /* write(1, 0x600000, 4): same fixup path through the write handler -> -EFAULT */
	"	movl $1, %edi\n	movl $0x600000, %esi\n	movl $4, %edx\n"
	"	syscall\n"
	"	cmpq $-14, %rax\n"
	"	movl $47, %edi\n	jne fail\n"
	"	movl $0, %eax\n"                 /* read(0, 0x600000, 4): copy-OUT class through the real #PF fixup -> -EFAULT */
	"	movl $0, %edi\n	movl $0x600000, %esi\n	movl $4, %edx\n"
	"	syscall\n"
	"	cmpq $-14, %rax\n"
	"	movl $48, %edi\n	jne fail\n"
	"	movl $0, %eax\n"                 /* read(0, 8, 4): rejected by the range predicate -> -EFAULT */
	"	movl $0, %edi\n	movl $8, %esi\n	movl $4, %edx\n"
	"	syscall\n"
	"	cmpq $-14, %rax\n"
	"	movl $49, %edi\n	jne fail\n"
	"	subq $32, %rsp\n	movq $0, (%rsp)\n	movq $0, 8(%rsp)\n"
	"	movl $318, %eax\n"                /* getrandom(buf, 16, GRND_INSECURE) -> 16 (unseeded: NOT secure bytes) */
	"	movq %rsp, %rdi\n	movl $16, %esi\n	movl $4, %edx\n"
	"	syscall\n"
	"	cmpq $16, %rax\n"
	"	movl $30, %edi\n	jne fail\n"
	"	movq (%rsp), %rcx\n	orq 8(%rsp), %rcx\n"   /* 16 bytes, not all zero */
	"	movl $31, %edi\n	jz fail\n"
	"	movl $318, %eax\n"                /* getrandom(buf, 16, GRND_RANDOM|GRND_INSECURE) -> -EINVAL (dispatcher, before the backend) */
	"	movq %rsp, %rdi\n	movl $16, %esi\n	movl $6, %edx\n"
	"	syscall\n"
	"	cmpq $-22, %rax\n"
	"	movl $32, %edi\n	jne fail\n"
	"	movl $318, %eax\n"                /* getrandom(buf, 16, GRND_NONBLOCK): 16 if the RNG is seeded, -EAGAIN if not; both accepted, reported */
	"	movq %rsp, %rdi\n	movl $16, %esi\n	movl $1, %edx\n"
	"	syscall\n"
	"	cmpq $16, %rax\n	je 5f\n"
	"	cmpq $-11, %rax\n"
	"	movl $33, %edi\n	jne fail\n"
	"	leaq rng_unseeded(%rip), %rsi\n	movl $(rng_unseeded_end - rng_unseeded), %edx\n	jmp 6f\n"
	"5:\tleaq rng_seeded(%rip), %rsi\n	movl $(rng_seeded_end - rng_seeded), %edx\n"
	"6:\tmovl $1, %eax\n	movl $1, %edi\n	syscall\n	addq $32, %rsp\n"
	"	movq $0x1111, %rbx\n"            /* fork round trip: callee-saved markers, fork, child + parent verify */
	"	movq $0x2222, %rbp\n"
	"	movq $0x3333, %r12\n"
	"	movq $0x4444, %r13\n"
	"	movq $0x5555, %r14\n"
	"	movq $0x6666, %r15\n"
	"	subq $16, %rsp\n"                 /* status slot at (%rsp); the child never touches the stack */
	"	movl $0xDEAD, (%rsp)\n"
	"	movl $57, %eax\n"                 /* fork */
	"	syscall\n"
	"	testq %rax, %rax\n"
	"	jz 5f\n"                         /* child: rax == 0 */
	"	cmpq $2, %rax\n"                 /* parent: child pid from the backend */
	"	movl $13, %edi\n	jne fail\n"
	"	cmpq $0x1111, %rbx\n	movl $14, %edi\n	jne fail\n"
	"	cmpq $0x2222, %rbp\n	movl $14, %edi\n	jne fail\n"
	"	cmpq $0x3333, %r12\n	movl $14, %edi\n	jne fail\n"
	"	cmpq $0x4444, %r13\n	movl $14, %edi\n	jne fail\n"
	"	cmpq $0x5555, %r14\n	movl $14, %edi\n	jne fail\n"
	"	cmpq $0x6666, %r15\n	movl $14, %edi\n	jne fail\n"
	"	movl $61, %eax\n"                 /* wait4(-1, &status, 0, 0) runs the child, returns its pid */
	"	movq $-1, %rdi\n"
	"	movq %rsp, %rsi\n"
	"	xorl %edx, %edx\n"
	"	xorl %r10d, %r10d\n"
	"	syscall\n"
	"	cmpq $2, %rax\n"
	"	movl $15, %edi\n	jne fail\n"
	"	cmpl $0x0700, (%rsp)\n"          /* child exited with 7: WEXITSTATUS = 7 */
	"	movl $16, %edi\n	jne fail\n"
	"	cmpq $0x6666, %r15\n	movl $17, %edi\n	jne fail\n"  /* still intact after the child ran */
	"	jmp 6f\n"
	"5:	cmpq $0x1111, %rbx\n	jne 7f\n"  /* child sees the parent's registers */
	"	cmpq $0x2222, %rbp\n	jne 7f\n"
	"	cmpq $0x3333, %r12\n	jne 7f\n"
	"	cmpq $0x4444, %r13\n	jne 7f\n"
	"	cmpq $0x5555, %r14\n	jne 7f\n"
	"	cmpq $0x6666, %r15\n	jne 7f\n"
	"	movl $60, %eax\n	movl $7, %edi\n	syscall\n	ud2\n"
	"7:	movl $60, %eax\n	movl $21, %edi\n	syscall\n	ud2\n"
	"6:\n"
	"	movl $169, %eax\n"                /* reboot with bad magic1 -> -EINVAL */
	"	movl $0xfee1deae, %edi\n"
	"	movl $672274793, %esi\n"
	"	movl $0x4321fedc, %edx\n"
	"	xorl %r10d, %r10d\n"
	"	syscall\n"
	"	cmpq $-22, %rax\n"
	"	movl $18, %edi\n	jne fail\n"
	"	movl $169, %eax\n"                /* reboot with unknown cmd -> -EINVAL */
	"	movl $0xfee1dead, %edi\n"
	"	movl $672274793, %esi\n"
	"	movl $0x1234, %edx\n"
	"	xorl %r10d, %r10d\n"
	"	syscall\n"
	"	cmpq $-22, %rax\n"
	"	movl $19, %edi\n	jne fail\n"
	"	movl $169, %eax\n"                /* reboot(POWER_OFF, verdict 0): ends the QEMU run via the test backend */
	"	movl $0xfee1dead, %edi\n"
	"	movl $672274793, %esi\n"
	"	movl $0x4321fedc, %edx\n"
	VERDICT_INSN                    /* r10 = verdict; --negative sets it to 1 */
	"	syscall\n"
	"	movl $22, %edi\n"               /* reboot returned: failure */
	"fail:	movl $60, %eax\n"            /* exit(edi) */
	"	syscall\n"
	"	ud2\n"
	"msg:	.ascii \"hello from ring 3 via real dispatcher\\n\"\n"
	"msg_end:\n"
	"rng_unseeded:	.ascii \"getrandom(NONBLOCK): -EAGAIN, RNG unseeded\\n\"\n"
	"rng_unseeded_end:\n"
	"rng_seeded:	.ascii \"getrandom(NONBLOCK): 16 bytes, RNG seeded\\n\"\n"
	"rng_seeded_end:\n"
	"msg2:	.ascii \"[writev part 2]\\n\"\n"
	"msg2_end:\n"
	"ax_sc_end:\n"
	".popsection\n");
#endif
extern const uint8_t ax_sc_start[], ax_sc_end[];

static void __attribute__((unused)) qemu_exit(int ok) { __asm__ volatile("outb %0, %1" : : "a"((uint8_t)(ok ? 0x10 : 0x11)), "Nd"((uint16_t)0xf4)); for (;;) __asm__ volatile("cli; hlt"); }

static uint64_t hhdm;
static uint64_t cr3_read(void) { uint64_t v; __asm__ volatile("movq %%cr3, %0" : "=r"(v)); return v; }
static uint64_t v2p(uint64_t va)
{
	uint64_t *t = (uint64_t *)(hhdm + (cr3_read() & 0x000FFFFFFFFFF000ULL));
	static const int sh[4] = { 39, 30, 21, 12 };
	for (int l = 0; l < 4; l++) {
		uint64_t e = t[(va >> sh[l]) & 511];
		if (!(e & PG_P)) return 0;
		if (l == 3 || (e & 0x80)) {
			uint64_t mask = (1ULL << sh[l]) - 1;
			return (e & 0x000FFFFFFFFFF000ULL & ~mask) | (va & mask);
		}
		t = (uint64_t *)(hhdm + (e & 0x000FFFFFFFFFF000ULL));
	}
	return 0;
}

#ifndef AX_SYSCALL_BOOT
/* ---- stub backend ---- */
#ifdef AX_NEG_FIXUP   /* mutation: a user copy with no fixup entry; the in-range unmapped pointer must then fail the run, not hang or reset */
static int cp_from(void *d, uint64_t s, size_t n) { for (size_t i = 0; i < n; i++) ((char *)d)[i] = ((const char *)(uintptr_t)s)[i]; return 0; }
#else
#define cp_from ax_arch_copy_from_user
#endif
#define cp_to ax_arch_copy_to_user
static inline void qexit(int ok) { __asm__ volatile("outb %0, %1" : : "a"((uint8_t)(ok ? 0x10 : 0x11)), "Nd"((uint16_t)0xf4)); for (;;) __asm__ volatile("cli; hlt"); }
/* a kernel #PF with no fixup entry is a test FAIL (exit 35), never a panic/hang or a reset that QEMU reports as rc 0 */
static int pf_hook(struct ax_regs *r)
{
	uint64_t cr2; __asm__ volatile("movq %%cr2, %0" : "=r"(cr2));
	if (ax_fixup_lookup(r->rip)) return 0;   /* let ax_pf_handle apply the fixup */
	printk("AXV-TEST FAIL syscall.ring3_kernel_pf_without_fixup rip=0x%lx cr2=0x%lx\n", r->rip, cr2);
	qexit(0);
	return 1;
}
/* console_read stub for the read(0, ...) guest cases: always has n bytes ready, so the handler reaches ax_copy_to_user */
static int64_t con_read(void *b, size_t n) { for (size_t i = 0; i < n; i++) ((char *)b)[i] = (char)('a' + (i & 15)); return (int64_t)n; }
static int64_t con_write(const void *b, size_t n) { for (size_t i = 0; i < n; i++) printk("%c", ((const char *)b)[i]); return (int64_t)n; }
#ifdef AX_NEG_DISPATCH
static int64_t stub_getpid(void) { return 2; }   /* mutation: the guest's getpid==1 check must fail */
#else
static int64_t stub_getpid(void) { return 1; }
#endif

/* ---- cooperative fork scaffolding (no scheduler, no COW: shared address space; the test child
 * never touches the user stack). fork saves a frame copy; wait4 runs the child on its own kernel stack
 * and __builtin_longjmp()s back when the child exits. ---- */
static uint8_t child_kstack[16384] __attribute__((aligned(16)));
static ax_syscall_frame_t child_frame;
static int have_child, in_child, child_status;
static void *wait_jb[5];
/* fake process-group/signal backends (c3-c6): the guest proves the real handlers reach a backend with exact ids; nothing is sent */
#ifdef AX_NEG_KILL   /* mutation: the marker is wrong, guest check 42 must fail */
static int64_t stub_getpgrp(void) { return 4243; }
#else
static int64_t stub_getpgrp(void) { return 4242; }
#endif
static int64_t stub_getpgid(int64_t pid) { (void)pid; return 1; }   /* never reached: the guest passes pid -1, rejected by the dispatcher */
static int64_t stub_kill(int64_t pid, int64_t sig) { return (pid == 1234 && sig == 10) ? 0 : -AX_EINVAL; }
static int64_t stub_rt_sigsuspend(const uint64_t *m, uint64_t sz) { (void)m; (void)sz; return -AX_EINTR; }   /* never reached: the guest passes a bad pointer */
static int64_t stub_fork(const ax_syscall_frame_t *f)
{
	child_frame = *f;            /* includes rbx..r15 and user_sp from the stub */
	have_child = 1;
	return 2;                    /* child pid */
}
static int64_t __attribute__((noinline)) stub_wait4(int64_t pid, int *kstatus, uint64_t options)
{
	(void)pid; (void)options;
	if (!have_child) return -AX_ECHILD;
	if (__builtin_setjmp(wait_jb) == 0) {
		in_child = 1;
		ax_usermode_set_kstack((uint64_t)(uintptr_t)(child_kstack + sizeof child_kstack));
		ax_enter_user_frame(&child_frame, child_frame.user_sp);   /* rax = 0 in the child */
	}
	/* back here after the child's exit(): continue the parent's wait4 */
	ax_usermode_set_kstack((uint64_t)(uintptr_t)(kstack + sizeof kstack));
	in_child = 0; have_child = 0;
	*kstatus = child_status;
	return 2;
}
static void stub_exit(int status, int whole)
{
	(void)whole;
	if (in_child) {
		child_status = (status & 0xff) << 8;
		printk("AXV-TEST child exit status=%d\n", status);
		__builtin_longjmp(wait_jb, 1);
	}
	printk("AXV-TEST %s syscall.ring3_dispatch (exit status=%d; nonzero = number of the failed check)\n",
	       status == 0 ? "PASS" : "FAIL", status);
	printk("AXV-TEST END syscall-ring3 pass=%d fail=%d skip=0\n", status == 0, status != 0);
	qemu_exit(status == 0);
}

extern int64_t ax_test_shutdown(int how, int status);   /* ops_test_shutdown.c, needs -DAX_TEST_BUILD */
static int64_t stub_shutdown(int how, int status)
{
	printk("AXV-TEST reboot how=%d verdict=%d\n", how, status);
	printk("AXV-TEST %s syscall.ring3_dispatch (verdict=%d via reboot(2); exit status of failed check is printed by exit path)\n",
	       status == 0 ? "PASS" : "FAIL", status);
	printk("AXV-TEST END syscall-ring3 pass=%d fail=%d skip=0\n", status == 0, status != 0);
	return ax_test_shutdown(how, status);
}

#ifdef AX_NEG_RANDOM   /* mutation: a backend that claims n bytes but writes zeros: guest check 31 must fail */
static long rng_backend(void *b, size_t n, unsigned fl) { (void)fl; char *c = b; for (size_t i = 0; i < n; i++) c[i] = 0; return (long)n; }
#else
#define rng_backend ax_rng_getrandom
#endif

#endif /* !AX_SYSCALL_BOOT */

void ax_syscall_ring3_selftest(void)
{
#ifndef AX_SYSCALL_BOOT
	ax_exception_set_hook(14, pf_hook);   /* pf_hook lives in the stub-guest block; the boot guest never faults on purpose */
	static const ax_syscall_ops_t ops = {
		.arch_copy_from_user = cp_from, .arch_copy_to_user = cp_to,
		.console_write = con_write, .console_read = con_read, .getpid = stub_getpid, .exit = stub_exit,
		.fork = stub_fork, .wait4 = stub_wait4, .shutdown = stub_shutdown,
		.random_fill = rng_backend,
		.kill = stub_kill, .getpgrp = stub_getpgrp, .getpgid = stub_getpgid, .rt_sigsuspend = stub_rt_sigsuspend,
	};
#endif
	printk("AXV-TEST BEGIN syscall-ring3\n");
#ifdef AX_RNG_BOOT_INIT   /* optional: seed the RNG first (EXTRA_CFLAGS=-DAX_RNG_BOOT_INIT); default kmain does not */
	random_boot_init();
#endif
	printk("syscall-ring3: rng_seed_state=%u (0 unseeded, 1 weak, 2 seeded; random_boot_init only with -DAX_RNG_BOOT_INIT)\n", rng_seed_state());
	hhdm = limine_hhdm_request.response->offset;
	uint64_t *cur = (uint64_t *)(hhdm + (cr3_read() & 0x000FFFFFFFFFF000ULL));
	for (int i = 256; i < 512; i++) pml4[i] = cur[i];

	uint64_t lo, hi;
	__asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000080u));
	uint64_t nx = ((lo >> 11) & 1) ? PG_NX : 0;
	for (size_t i = 0; i < (size_t)(ax_sc_end - ax_sc_start); i++) ucode_page[i] = ax_sc_start[i];

	pml4[0] = v2p((uint64_t)(uintptr_t)pdpt) | PG_P | PG_W | PG_U;
	pdpt[0] = v2p((uint64_t)(uintptr_t)pd) | PG_P | PG_W | PG_U;
	pd[2]   = v2p((uint64_t)(uintptr_t)pt) | PG_P | PG_W | PG_U;
	pt[0]   = v2p((uint64_t)(uintptr_t)ucode_page) | PG_P | PG_U;
	pt[1]   = v2p((uint64_t)(uintptr_t)ustack_page) | PG_P | PG_W | PG_U | nx;

#ifdef AX_SYSCALL_BOOT
	printk("syscall: boot ops installed, %u slots\n", ax_syscall_boot_init());   /* the real boot table, not a table of this test */
#else
	ax_syscall_init(&ops);   /* real tables, real handlers */
#endif
	ax_usermode_init((uint64_t)(uintptr_t)(kstack + sizeof kstack));
	__asm__ volatile("movq %0, %%cr3" : : "r"(v2p((uint64_t)(uintptr_t)pml4)) : "memory");
	ax_enter_user(UCODE_VA, USTACK_VA + 4096);
}
