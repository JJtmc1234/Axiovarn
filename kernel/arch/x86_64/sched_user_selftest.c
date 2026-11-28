/* SPDX-License-Identifier: GPL-3.0-only */
/* QEMU test: scheduler + ring 3 (T008, L05-W08). Enable with
 *   CFLAGS=-DAX_SCHED_USER_SELFTEST LDFLAGS=--wrap=kmain   (tests/qemu/sched-user.sh)
 * TEST SCAFFOLDING until T005 gives real address spaces: one private PML4 (kernel half shared),
 * one user code page, two user stack pages. Two user-marked threads run the same ring 3 program
 * on their own kernel stacks and user stacks:
 *   arch_prctl(ARCH_SET_FS, rsp) ; 4 x { sched_yield() ; arch_prctl(ARCH_GET_FS) must equal rsp } ; exit(0)
 * sched_yield from ring 3 enters the kernel on the thread's own kernel stack (RSP0/gs:0 set by the
 * scheduler hook), switches to the other thread mid-syscall, and returns later. Wrong FS base or a
 * shared kernel stack makes the user program exit(1) or crash. The verdict comes from kernel-side
 * counters, not constants. Needs W12 (usermode), L04 (gdt), W10 (syscall_dispatch) headers. */
#ifdef AX_SCHED_USER_SELFTEST
#include <ax/sched.h>
#include <ax/usermode.h>
#include <ax/arch_user.h>
#include <ax/gdt.h>
#include <ax/printk.h>
#include <ax/serial.h>
#include <ax/limine.h>
#ifdef AX_SCHED_BOOT
#include <ax/sched_boot.h>
#endif

extern volatile struct limine_hhdm_request limine_hhdm_request;

#define PG_P 1ULL
#define PG_W 2ULL
#define PG_U 4ULL
#define PG_NX (1ULL << 63)
#define UCODE_VA   0x400000ULL
#define USTACK0_TOP 0x402000ULL      /* stack page 0x401000 */
#define USTACK1_TOP 0x403000ULL      /* stack page 0x402000 */

static uint64_t pml4[512] __attribute__((aligned(4096)));
static uint64_t pdpt[512] __attribute__((aligned(4096)));
static uint64_t pd[512] __attribute__((aligned(4096)));
static uint64_t pt[512] __attribute__((aligned(4096)));
static uint8_t ucode_page[4096] __attribute__((aligned(4096)));
static uint8_t ustack_pages[2][4096] __attribute__((aligned(4096)));

__asm__(
	".pushsection .rodata\n.global axsu_start\n.global axsu_end\naxsu_start:\n"
	"	movq %rsp, %r12\n"
	"	movl $158, %eax\n	movl $0x1002, %edi\n	movq %r12, %rsi\n	syscall\n"   /* SET_FS = rsp */
	"	movl $4, %r13d\n"
	"1:	movl $24, %eax\n	syscall\n"                                            /* sched_yield */
	"	movl $158, %eax\n	movl $0x1003, %edi\n	leaq -8(%rsp), %rsi\n	syscall\n" /* GET_FS -> [rsp-8] */
	"	cmpq %r12, -8(%rsp)\n	jne 2f\n"
	"	decl %r13d\n	jnz 1b\n"
	"	movl $60, %eax\n	xorl %edi, %edi\n	syscall\n	ud2\n"
	"2:	movl $60, %eax\n	movl $1, %edi\n	syscall\n	ud2\n"
	"axsu_end:\n.popsection\n");

/* Program 2 (fork): callee-saved registers set, fork(), then parent and child each verify them. The
 * child must see rax == 0 (takes the jz), the parent a non-zero pid. Exit 0 = regs intact. */
__asm__(
	".pushsection .rodata\n.global axsf_start\n.global axsf_end\naxsf_start:\n"
	"	movl $0x1111, %ebx\n	movl $0x2222, %r12d\n	movl $0x3333, %r13d\n"
	"	movl $0x4444, %r14d\n	movl $0x5555, %r15d\n	movl $0x6666, %ebp\n"
	"	movl $57, %eax\n	syscall\n"
	"	testq %rax, %rax\n	jz 3f\n"
	"	movl $0, %edi\n	jmp 4f\n"                 /* parent: nonzero pid */
	"3:	movl $100, %edi\n"                          /* child: rax == 0 */
	"4:	cmpq $0x1111, %rbx\n	jne 5f\n	cmpq $0x2222, %r12\n	jne 5f\n	cmpq $0x3333, %r13\n	jne 5f\n"
	"	cmpq $0x4444, %r14\n	jne 5f\n	cmpq $0x5555, %r15\n	jne 5f\n	cmpq $0x6666, %rbp\n	jne 5f\n"
	"	movl $60, %eax\n	syscall\n	ud2\n"          /* exit(0) parent / exit(100) child */
	"5:	movl $60, %eax\n	addl $1, %edi\n	syscall\n	ud2\n"   /* regs wrong: exit(1) parent / 101 child */
	"axsf_end:\n.popsection\n");
extern const uint8_t axsu_start[], axsu_end[], axsf_start[], axsf_end[];
#define FORKPROG_OFF 0x400

static uint64_t hhdm;
static uint64_t cr3_read(void) { uint64_t v; __asm__ volatile("movq %%cr3, %0" : "=r"(v)); return v; }
static uint64_t v2p(uint64_t va)
{
	uint64_t *t = (uint64_t *)(hhdm + (cr3_read() & 0x000FFFFFFFFFF000ULL));
	static const int sh[4] = { 39, 30, 21, 12 };
	for (int l = 0; l < 4; l++) {
		uint64_t e = t[(va >> sh[l]) & 511];
		if (!(e & PG_P)) return 0;
		if (l == 3 || (e & 0x80)) { uint64_t m = (1ULL << sh[l]) - 1; return (e & 0x000FFFFFFFFFF000ULL & ~m) | (va & m); }
		t = (uint64_t *)(hhdm + (e & 0x000FFFFFFFFFF000ULL));
	}
	return 0;
}

#define MAXT 2
static struct ax_thread uthr[MAXT];
static uint8_t ukstack[MAXT][16384] __attribute__((aligned(16)));
static struct ax_thread *tp[MAXT];
static int yields[MAXT], getfs_ok[MAXT], setfs_ok[MAXT], exited[MAXT], exit_code[MAXT];

/* The kernel has no memcpy yet (and a struct assignment makes the compiler emit one), so copy by hand. */
static void copy_words(void *dst, const void *src, size_t n)
{
	typedef uint64_t __attribute__((may_alias)) u64a;
	u64a *d = dst; const u64a *sp = src;
	for (size_t i = 0; i < n / 8; i++) d[i] = sp[i];
}

static struct ax_thread cthr, pthr;
static uint8_t ckstack[16384] __attribute__((aligned(16))), pkstack[16384] __attribute__((aligned(16)));
struct fork_start { ax_syscall_frame_t frame; uint64_t sp; };
static struct fork_start fstart;
_Static_assert(sizeof(ax_syscall_frame_t) % 8 == 0 && sizeof(struct fork_start) % 8 == 0, "copy_words copies whole 8-byte words");
static int nforks, fork_exit[2] = { -1, -1 };   /* [0] parent, [1] child */
static void child_entry(void *arg)                  /* same shape as W11's proc_sched.c child_entry */
{
	struct fork_start cs;
	copy_words(&cs, arg, sizeof cs);
	ax_enter_user_frame(&cs.frame, cs.sp);
}
static int tidx(void) { return ax_sched_current() == tp[0] ? 0 : 1; }

static ax_sysret_t dispatch(ax_syscall_frame_t *f)
{
	int me = tidx();
	switch (f->nr) {
	case 158:   /* arch_prctl */
		if (f->arg[0] == 0x1002) { int r = ax_arch_set_fs_base(f->arg[1]); setfs_ok[me] += (r == 0); return r; }
		if (f->arg[0] == 0x1003) {
			uint64_t v = ax_arch_get_fs_base();
			*(uint64_t *)(uintptr_t)f->arg[1] = v;
			getfs_ok[me]++;
			return 0;
		}
		return -22;
	case 24: {  /* sched_yield: switches threads in the middle of a syscall, on this thread's kernel stack */
		yields[me]++;
		ax_sched_yield();
		return 0;
	}
	case 57: {  /* fork */
		copy_words(&fstart.frame, f, sizeof fstart.frame);
#ifdef AX_SCHED_USER_NEG_FORKREGS
		fstart.frame.rbx = 0;                        /* negative control: child loses a callee-saved reg */
#endif
		fstart.sp = USTACK1_TOP;
		struct ax_thread *c = ax_thread_init_static(&cthr, ckstack, sizeof ckstack, "child", child_entry, &fstart);
		ax_thread_set_user(c, 0);
		ax_thread_start(c);
		nforks++;
		return 1;                                    /* parent gets a nonzero "pid" */
	}
	case 60:
		if (ax_sched_current() == &cthr || ax_sched_current() == &pthr) {
			int ci = ax_sched_current() == &cthr;
			fork_exit[ci] = (int)f->arg[0];
			ax_thread_exit((int)f->arg[0]);
		}
		exited[me] = 1; exit_code[me] = (int)f->arg[0];
		ax_thread_exit((int)f->arg[0]);
	}
	return -38;
}

static void user_entry2(void *arg)
{
	ax_enter_user(UCODE_VA + FORKPROG_OFF, (uint64_t)(uintptr_t)arg);
}

static void user_entry(void *arg)
{
	uint64_t top = (uint64_t)(uintptr_t)arg;
	ax_enter_user(UCODE_VA, top);
}

static int pass, fail;
static void result(const char *n, int ok)
{
	printk("AXV-TEST %s sched_user.%s\n", ok ? "PASS" : "FAIL", n);
	if (ok) pass++; else fail++;
}
static inline void outb_(uint16_t p, uint8_t v) { __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(p)); }

void __wrap_kmain(void)
{
	serial_init();
	printk("Axiovarn kernel booted (sched user selftest build)\n");
	printk("AXV-TEST BEGIN sched_user\n");
	outb_(0x21, 0xff); outb_(0xa1, 0xff);                 /* mask legacy PIC: no IDT in this test */
	hhdm = limine_hhdm_request.response->offset;
	ax_gdt_init();
	uint64_t *cur = (uint64_t *)(hhdm + (cr3_read() & 0x000FFFFFFFFFF000ULL));
	for (int i = 256; i < 512; i++) pml4[i] = cur[i];
	uint64_t efer_lo, efer_hi;
	__asm__ volatile("rdmsr" : "=a"(efer_lo), "=d"(efer_hi) : "c"(0xC0000080u));
	uint64_t nx = ((efer_lo >> 11) & 1) ? PG_NX : 0;
	for (size_t i = 0; i < (size_t)(axsu_end - axsu_start); i++) ucode_page[i] = axsu_start[i];
	pml4[0] = v2p((uint64_t)(uintptr_t)pdpt) | PG_P | PG_W | PG_U;
	pdpt[0] = v2p((uint64_t)(uintptr_t)pd) | PG_P | PG_W | PG_U;
	pd[2]   = v2p((uint64_t)(uintptr_t)pt) | PG_P | PG_W | PG_U;
	pt[0]   = v2p((uint64_t)(uintptr_t)ucode_page) | PG_P | PG_U;
	pt[1]   = v2p((uint64_t)(uintptr_t)ustack_pages[0]) | PG_P | PG_W | PG_U | nx;
	pt[2]   = v2p((uint64_t)(uintptr_t)ustack_pages[1]) | PG_P | PG_W | PG_U | nx;
	__asm__ volatile("movq %0, %%cr3" : : "r"(v2p((uint64_t)(uintptr_t)pml4)) : "memory");

	ax_usermode_set_dispatch_hook(dispatch);
#ifdef AX_SCHED_BOOT
	/* real-boot bring-up path under test: ax_sched_boot_init() does sched init + arch bind + usermode init */
	ax_sched_boot_init();
	{
		uint64_t efer_a, efer_d, lstar_a, lstar_d;
		__asm__ volatile("rdmsr" : "=a"(efer_a), "=d"(efer_d) : "c"(0xC0000080u));
		__asm__ volatile("rdmsr" : "=a"(lstar_a), "=d"(lstar_d) : "c"(0xC0000082u));
		uint64_t top = ax_sched_boot_kstack_top();
		uint64_t lv = (uint64_t)(uintptr_t)&lv;
		result("boot-init-syscall-enabled", (efer_a & 1) && (lstar_a | (lstar_d << 32)) != 0);
		result("boot-init-kstack-dedicated", top && (top & 15) == 0 && !(lv >= top - AX_BOOT_USER_KSTACK_SIZE && lv < top));
		if (fail) {   /* do not enter ring 3 without SYSCALL set up */
			printk("AXV-TEST END sched_user pass=%d fail=%d skip=0\n", pass, fail);
			outb_(0xf4, 0x11);
			for (;;) __asm__ volatile("cli; hlt");
		}
	}
#else
	static uint8_t boot_kstack[16384] __attribute__((aligned(16)));
	ax_usermode_init((uint64_t)(uintptr_t)(boot_kstack + sizeof boot_kstack));
	ax_sched_init();
	ax_sched_arch_bind();
#endif
	tp[0] = ax_thread_create_static(&uthr[0], ukstack[0], sizeof ukstack[0], "u0", user_entry, (void *)USTACK0_TOP);
	tp[1] = ax_thread_create_static(&uthr[1], ukstack[1], sizeof ukstack[1], "u1", user_entry, (void *)USTACK1_TOP);
	ax_thread_set_user(tp[0], 0); ax_thread_set_user(tp[1], 0);
	result("threads-created", tp[0] && tp[1] && tp[0]->kstack_top != tp[1]->kstack_top);

	while (ax_sched_ready_count()) ax_sched_yield();     /* idle: run both until they exit */
	ax_sched_yield();

	result("both-exited-0", exited[0] && exited[1] && exit_code[0] == 0 && exit_code[1] == 0);
	result("fs-base-survived-ring3-switches", setfs_ok[0] == 1 && setfs_ok[1] == 1 && getfs_ok[0] == 4 && getfs_ok[1] == 4);
	result("yielded-4-times-each", yields[0] == 4 && yields[1] == 4);
	/* ---- phase 2: fork child resumes via ax_enter_user_frame ---- */
	for (size_t i = 0; i < (size_t)(axsf_end - axsf_start); i++) ucode_page[FORKPROG_OFF + i] = axsf_start[i];
	ax_thread_create_static(&pthr, pkstack, sizeof pkstack, "parent", user_entry2, (void *)USTACK0_TOP);
	ax_thread_set_user(&pthr, 0);
	while (ax_sched_ready_count()) ax_sched_yield();
	ax_sched_yield();
	result("fork-created-one-child", nforks == 1);
	result("fork-parent-saw-nonzero-and-kept-callee-saved", fork_exit[0] == 0);
	result("fork-child-saw-rax0-and-parent-callee-saved", fork_exit[1] == 100);

	result("switched-inside-syscalls", ax_sched_switch_count() >= 8);
	printk("AXV-TEST END sched_user pass=%d fail=%d skip=0\n", pass, fail);
	outb_(0xf4, fail ? 0x11 : 0x10);
	for (;;) __asm__ volatile("cli; hlt");
}
#endif
