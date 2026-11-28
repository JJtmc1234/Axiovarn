/* SPDX-License-Identifier: GPL-3.0-only */
/* Enable with: make CFLAGS=-DAX_USERMODE_SELFTEST LDFLAGS=--wrap=kmain (see tests/qemu/usermode.sh).
 * Then __wrap_kmain below replaces kmain, so L06's main.c stays untouched.
 *
 * In-QEMU ring 3 smoke test (T008, L05-W12). TEST SCAFFOLDING until T005 provides real paging:
 * it builds a private PML4 (kernel half copied from the live one) with one user code page and
 * one user stack page, loads it, and enters ring 3 through ax_enter_user(). A tiny user
 * program proves: CS is ring 3, SYSCALL reaches the stub, registers survive, SYSRET returns,
 * write/exit work. Result goes out on serial with AXV-TEST markers, then isa-debug-exit 0x10/0x11.
 * Without the AX_USERMODE_SELFTEST define this file only provides ax_usermode_selftest(), uncalled. */
#include <ax/usermode.h>
#include <ax/printk.h>
#include <ax/gdt.h>
#include <ax/fixup.h>
#include <ax/arch_user.h>
#include <ax/limine.h>

extern volatile struct limine_hhdm_request limine_hhdm_request;

#define PG_P 1ULL
#define PG_W 2ULL
#define PG_U 4ULL
#define PG_NX (1ULL << 63)
#define UCODE_VA 0x400000ULL
#define USTACK_VA 0x401000ULL

static uint64_t pml4[512] __attribute__((aligned(4096)));
static uint64_t pdpt[512] __attribute__((aligned(4096)));
static uint64_t pd[512] __attribute__((aligned(4096)));
static uint64_t pt[512] __attribute__((aligned(4096)));
static uint8_t ucode_page[4096] __attribute__((aligned(4096)));
static uint8_t ustack_page[4096] __attribute__((aligned(4096)));
static uint8_t kstack[16384] __attribute__((aligned(16)));

/* User program, position independent, copied to UCODE_VA. */
__asm__(
	".pushsection .rodata\n"
	".global ax_ut_start\n.global ax_ut_end\n"
	"ax_ut_start:\n"
	"	movq %cs, %rdi\n"            /* syscall 39 with arg0 = CS (must be 0x23) */
	"	movl $39, %eax\n"
	"	syscall\n"
	"	movq $0x1234, %r8\n"         /* registers other than rax/rcx/r11 must survive */
	"	movq $0x5678, %r9\n"
	"	movl $39, %eax\n"
	"	movq $0xAA, %rdi\n"
	"	syscall\n"
	"	cmpq $0x1234, %r8\n"
	"	jne 2f\n"
	"	cmpq $0x5678, %r9\n"
	"	jne 2f\n"
	"	cmpq $0xAA, %rdi\n"
	"	jne 2f\n"
	"	pushq %rdi\n"                /* user stack works */
	"	popq %rdi\n"
	"	movl $1, %eax\n"             /* write(1, msg, len) */
	"	movl $1, %edi\n"
	"	leaq msg(%rip), %rsi\n"
	"	movl $(msg_end - msg), %edx\n"
	"	syscall\n"
	/* callee-saved registers survive a plain syscall (stub saves/restores them in the frame) */
	"	movq $0x1111, %rbx\n"
	"	movq $0x2222, %rbp\n"
	"	movq $0x3333, %r12\n"
	"	movq $0x4444, %r13\n"
	"	movq $0x5555, %r14\n"
	"	movq $0x6666, %r15\n"
	"	movl $39, %eax\n"
	"	movq $0xBB, %rdi\n"
	"	syscall\n"
	"	call check_markers\n"
	"	testl %eax, %eax\n"
	"	jnz 2f\n"
	/* fork path: the hook resumes a "child" via ax_enter_user_frame; the parent never resumes */
	"	movq $0xA1, %rdi\n"
	"	movq $0xA2, %rsi\n"
	"	movq $0xA3, %rdx\n"
	"	movq $0xA4, %r10\n"
	"	movq $0xA5, %r8\n"
	"	movq $0xA6, %r9\n"
	"	movl $57, %eax\n"
	"	syscall\n"
	"	testq %rax, %rax\n"
	"	jnz 4f\n"                   /* rax != 0: parent resumed, but the hook never returns to it */
	"	cmpq $0xA1, %rdi\n" "	jne 3f\n"    /* child: arg registers as at the syscall */
	"	cmpq $0xA2, %rsi\n" "	jne 3f\n"
	"	cmpq $0xA3, %rdx\n" "	jne 3f\n"
	"	cmpq $0xA4, %r10\n" "	jne 3f\n"
	"	cmpq $0xA5, %r8\n" "	jne 3f\n"
	"	cmpq $0xA6, %r9\n" "	jne 3f\n"
	"	call check_markers\n"       /* rbx rbp r12-r15 as at the syscall */
	"	testl %eax, %eax\n"
	"	jnz 3f\n"
	"	movq %rsp, %rdi\n"          /* report child rsp: hook checks it is the child stack */
	"	movl $40, %eax\n"
	"	syscall\n"
	"	movl $60, %eax\n"            /* child: exit(0) */
	"	xorl %edi, %edi\n"
	"	syscall\n"
	"	ud2\n"
	"3:	movl $60, %eax\n"            /* child: marker mismatch, exit(2) */
	"	movl $2, %edi\n"
	"	syscall\n"
	"	ud2\n"
	"4:	movl $60, %eax\n"            /* parent resumed unexpectedly, exit(3) */
	"	movl $3, %edi\n"
	"	syscall\n"
	"	ud2\n"
	"check_markers:\n"
	"	xorl %eax, %eax\n"
	"	cmpq $0x1111, %rbx\n" "	jne 5f\n"
	"	cmpq $0x2222, %rbp\n" "	jne 5f\n"
	"	cmpq $0x3333, %r12\n" "	jne 5f\n"
	"	cmpq $0x4444, %r13\n" "	jne 5f\n"
	"	cmpq $0x5555, %r14\n" "	jne 5f\n"
	"	cmpq $0x6666, %r15\n" "	jne 5f\n"
	"	ret\n"
	"5:	movl $1, %eax\n"
	"	ret\n"
	"2:	movl $60, %eax\n"            /* exit(1): register clobbered */
	"	movl $1, %edi\n"
	"	syscall\n"
	"	ud2\n"
	"msg:	.ascii \"hello from ring 3\\n\"\n"
	"msg_end:\n"
	"ax_ut_end:\n"
	".popsection\n");
extern const uint8_t ax_ut_start[], ax_ut_end[];

static inline void outb(uint16_t p, uint8_t v) { __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(p)); }
static void qemu_exit(int ok) { outb(0xf4, ok ? 0x10 : 0x11); for (;;) __asm__ volatile("cli; hlt"); }

static uint64_t hhdm;
static uint64_t cr3_read(void) { uint64_t v; __asm__ volatile("movq %%cr3, %0" : "=r"(v)); return v; }

/* Software walk of the live tables: kernel virtual -> physical. */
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


/* ---- Minimal test IDT: only #PF (vector 14), enough to prove the copy fixup. TEST SCAFFOLDING:
 * L04 owns the real IDT. Everything else triple-faults, which is fine for this test. ---- */
struct pf_frame { uint64_t err, rip, cs, rflags, rsp, ss; };
static int pf_fixups;
static struct { uint16_t lo, sel; uint8_t ist, attr; uint16_t mid; uint32_t hi, zero; } __attribute__((packed))
	idt[256] __attribute__((aligned(16)));

__attribute__((used)) static void pf_c(struct pf_frame *f)
{
	uint64_t cr2;
	__asm__ volatile("movq %%cr2, %0" : "=r"(cr2));
	uint64_t fix = ax_fixup_lookup(f->rip);
	if (fix && cr2 < 0x0000800000000000ULL) {
		pf_fixups++;
		f->rip = fix;
		return;
	}
	printk("AXV-TEST FAIL usermode.unhandled_pf rip=0x%lx cr2=0x%lx err=0x%lx\n", f->rip, cr2, f->err);
	qemu_exit(0);
}

__attribute__((naked)) static void pf_stub(void)
{
	__asm__ volatile(
		"pushq %rax\n\tpushq %rcx\n\tpushq %rdx\n\tpushq %rsi\n\tpushq %rdi\n\t"
		"pushq %r8\n\tpushq %r9\n\tpushq %r10\n\tpushq %r11\n\t"
		"leaq 72(%rsp), %rdi\n\t"      /* frame starts at the error code */
		"subq $8, %rsp\n\t"
		"cld\n\t"
		"call pf_c\n\t"
		"addq $8, %rsp\n\t"
		"popq %r11\n\tpopq %r10\n\tpopq %r9\n\tpopq %r8\n\t"
		"popq %rdi\n\tpopq %rsi\n\tpopq %rdx\n\tpopq %rcx\n\tpopq %rax\n\t"
		"addq $8, %rsp\n\t"            /* drop error code */
		"iretq\n\t");
}

static void load_test_idt(void)
{
	uint64_t a = (uint64_t)(uintptr_t)pf_stub;
	idt[14].lo = (uint16_t)a; idt[14].sel = AX_SEL_KCODE; idt[14].attr = 0x8E;
	idt[14].mid = (uint16_t)(a >> 16); idt[14].hi = (uint32_t)(a >> 32);
	struct { uint16_t lim; uint64_t base; } __attribute__((packed)) r = { sizeof idt - 1, (uint64_t)(uintptr_t)idt };
	__asm__ volatile("lidt %0" : : "m"(r));
}

static int t_fails;
static void t_check(const char *name, int ok)
{
	printk("AXV-TEST %s usermode.%s\n", ok ? "PASS" : "FAIL", name);
	if (!ok) t_fails++;
}

static void run_copy_tests(void)
{
	static const char pat[] = "fixup-copy-pattern";
	char back[32];
	for (int i = 0; i < 32; i++) back[i] = 0;
	/* valid user page 0x401000 (RW) is mapped in the private tables */
	t_check("copy_to_user_ok", ax_arch_copy_to_user(USTACK_VA, pat, sizeof pat) == 0);
	t_check("copy_from_user_ok", ax_arch_copy_from_user(back, USTACK_VA, sizeof pat) == 0);
	int same = 1;
	for (size_t i = 0; i < sizeof pat; i++) if (back[i] != pat[i]) same = 0;
	t_check("copy_roundtrip_data", same);
	int before = pf_fixups;
	/* in the user half, canonical, but unmapped: must fault and be fixed up, not panic */
	t_check("copy_from_unmapped_efault", ax_arch_copy_from_user(back, 0x700000000000ULL, 8) == -14);
	t_check("copy_to_unmapped_efault", ax_arch_copy_to_user(0x700000000000ULL, pat, 8) == -14);
	/* straddles the end of the mapped stack page into an unmapped one */
	t_check("copy_straddle_efault", ax_arch_copy_from_user(back, USTACK_VA + 4096 - 8, 16) == -14);
	t_check("pagefaults_were_fixed_up", pf_fixups - before == 3);
	t_check("copy_kernel_addr_rejected_by_range", ax_arch_copy_from_user(back, 0xffff800000000000ULL, 8) == -14 && pf_fixups - before == 3);
	t_check("copy_zero_len_ok", ax_arch_copy_from_user(back, 0x700000000000ULL, 0) == 0);
	/* usercheck (L04-W08): pointers below AX_USER_MIN (0x10000) are rejected by the shared range predicate: -EFAULT,
	 * no fault taken (pf_fixups unchanged), no panic. Before the predicate, p=8 passed the range check and faulted. */
	t_check("copy_from_ptr8_efault", ax_arch_copy_from_user(back, 8, 8) == -14);
	t_check("copy_to_ptr8_efault", ax_arch_copy_to_user(8, pat, 8) == -14);
	t_check("copy_from_ptr0_efault", ax_arch_copy_from_user(back, 0, 8) == -14);
	t_check("copy_from_0xFFFF_efault", ax_arch_copy_from_user(back, 0xFFFF, 1) == -14);
	t_check("copy_spanning_min_efault", ax_arch_copy_from_user(back, 0xFFF8, 16) == -14);
	t_check("copy_low_ptr_len0_ok", ax_arch_copy_from_user(back, 8, 0) == 0);
	t_check("low_ptr_took_no_fault", pf_fixups - before == 3);
	t_check("set_fs_base_ok", ax_arch_set_fs_base(0x7fff12345000ULL) == 0 && ax_arch_get_fs_base() == 0x7fff12345000ULL);
	t_check("set_fs_base_kernel_addr_einval", ax_arch_set_fs_base(0xffff800000000000ULL) == -22);
	ax_arch_set_fs_base(0);
}

static uint64_t child_sp;
static int child_rsp_ok;

static ax_sysret_t test_dispatch(ax_syscall_frame_t *f)
{
	static int cs_ok, regs_ok;
	switch (f->nr) {
	case 39:
		printk("AXV-TEST syscall nr=39 arg0=0x%lx user_ip=0x%lx user_sp=0x%lx\n",
		       f->arg[0], f->user_ip, f->user_sp);
		if (f->arg[0] == AX_SEL_UCODE) cs_ok = 1;      /* first call carries CS */
		if (f->arg[0] == 0xAA) regs_ok = 1;
		return 0;
	case 1: {
		const char *p = (const char *)(uintptr_t)f->arg[1];
		/* direct deref: test scaffolding on a mapped pointer, not a production path */
		printk("AXV-TEST user write: ");
		for (uint64_t i = 0; i < f->arg[2]; i++) printk("%c", p[i]);
		return (ax_sysret_t)f->arg[2];
	}
	case 57: {
		/* Fork path: copy the frame as W11 would, then resume the "child" right here. The parent never
		 * resumes. Child stack is the parent's minus 256 so a wrong rsp is detectable (syscall 40). */
		static ax_syscall_frame_t child;
		child = *f;
#ifdef AX_USERMODE_SELFTEST_NEGATIVE_FORK
		child.rbx = 0xDEAD;   /* negative control: corrupted child state must be caught by the user program */
#endif
		child_sp = f->user_sp - 256;
		printk("AXV-TEST fork hook: resuming child at ip=0x%lx sp=0x%lx\n", child.user_ip, child_sp);
		ax_enter_user_frame(&child, child_sp);
	}
	case 40:
		child_rsp_ok = (f->arg[0] == child_sp);
		printk("AXV-TEST child rsp=0x%lx expected=0x%lx\n", f->arg[0], child_sp);
		return 0;
	case 60: {
		int ok = f->arg[0] == 0 && cs_ok && regs_ok && t_fails == 0 && child_rsp_ok;
		printk("AXV-TEST %s usermode.ring3_syscall_roundtrip (exit=%lu cs_ring3=%d child_rsp_ok=%d)\n",
		       ok ? "PASS" : "FAIL", f->arg[0], cs_ok, child_rsp_ok);
		printk("AXV-TEST END usermode\n");
		qemu_exit(ok);
	}
	}
	return -38;
}

void ax_usermode_selftest(void)
{
	printk("AXV-TEST BEGIN usermode\n");
	hhdm = limine_hhdm_request.response->offset;
	uint64_t *cur = (uint64_t *)(hhdm + (cr3_read() & 0x000FFFFFFFFFF000ULL));
	for (int i = 256; i < 512; i++) pml4[i] = cur[i];      /* share the kernel half */

	uint64_t efer_lo, efer_hi;
	__asm__ volatile("rdmsr" : "=a"(efer_lo), "=d"(efer_hi) : "c"(0xC0000080u));
	uint64_t nx = ((efer_lo >> 11) & 1) ? PG_NX : 0;

	uint8_t *src = (uint8_t *)ax_ut_start;
	for (size_t i = 0; i < (size_t)(ax_ut_end - ax_ut_start); i++) ucode_page[i] = src[i];

	pml4[0] = v2p((uint64_t)(uintptr_t)pdpt) | PG_P | PG_W | PG_U;
	pdpt[0] = v2p((uint64_t)(uintptr_t)pd) | PG_P | PG_W | PG_U;
	pd[2]   = v2p((uint64_t)(uintptr_t)pt) | PG_P | PG_W | PG_U;          /* 0x400000 */
	pt[0]   = v2p((uint64_t)(uintptr_t)ucode_page) | PG_P | PG_U;          /* R X */
	pt[1]   = v2p((uint64_t)(uintptr_t)ustack_page) | PG_P | PG_W | PG_U | nx; /* R W, no exec */

	load_test_idt();
	__asm__ volatile("movq %0, %%cr3" : : "r"(v2p((uint64_t)(uintptr_t)pml4)) : "memory");
	run_copy_tests();
#if defined(AX_USERMODE_SELFTEST_NEGATIVE) || defined(AX_USERMODE_SELFTEST_NEGATIVE_PTR8)
	/* Negative control: a kernel-mode load from an unmapped user address with NO fixup entry. The
	 * #PF handler must NOT resume it: it prints "FAIL usermode.unhandled_pf" and exits with the FAIL code 35. If this
	 * ever fell through, we would reach ring 3 and exit 33, which tests/qemu/usermode.sh --negative
	 * reports as a broken control. */
	printk("AXV-TEST negative control: unregistered faulting load follows, expecting unhandled_pf\n");
#ifdef AX_USERMODE_SELFTEST_NEGATIVE_PTR8
	/* same, at pointer 8: models an UNPROTECTED copy (a test stub's plain loop) fed a pointer the old predicate accepted */
	{ uint64_t sink; __asm__ volatile("movq (%1), %0" : "=r"(sink) : "r"(8ULL) : "memory"); (void)sink; }
#else
	{ uint64_t sink; __asm__ volatile("movq (%1), %0" : "=r"(sink) : "r"(0x700000000000ULL) : "memory"); (void)sink; }
#endif
	printk("AXV-TEST FAIL usermode.negative_control_did_not_fault\n");
#endif
	ax_usermode_set_dispatch_hook(test_dispatch);
	ax_usermode_init((uint64_t)(uintptr_t)(kstack + sizeof kstack));
	printk("AXV-TEST entering ring 3: pml4_phys=0x%lx entry=0x%lx\n", v2p((uint64_t)(uintptr_t)pml4), (uint64_t)UCODE_VA);
	ax_enter_user(UCODE_VA, USTACK_VA + 4096);
}

#ifdef AX_USERMODE_SELFTEST
#include <ax/serial.h>
void __wrap_kmain(void)
{
	serial_init();
	printk("Axiovarn kernel booted (usermode selftest build)\n");
	ax_gdt_init();
	ax_usermode_selftest();
	for (;;) __asm__ volatile("hlt");
}
#endif
