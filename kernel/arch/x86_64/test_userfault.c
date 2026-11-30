/* SPDX-License-Identifier: MIT */
/* QEMU test: ax_exception_user_fault_hook (L04-W02). Build with -DAX_USERFAULT_TEST LDFLAGS=--wrap=kmain (tests/qemu/userfault.sh).
 * Ring 3 runs one deliberate fault per case; the test's strong hook records vector/err/cr2/cs/GS/IF, then "kills the process" by
 * starting the next case with ax_enter_user() from inside the hook (the hook never returns, the kernel stack is simply abandoned, like a
 * process kill that schedules away). After the last case it prints the verdict and ends with isa-debug-exit (0x10 = pass, rc 33).
 * -DAX_USERFAULT_NOHOOK: the strong hook is not compiled in, the weak default says "not handled", and the first fault (ud2) must PANIC
 * (negative control: tests/qemu/userfault.sh --negative looks for the #UD panic text and no PASS).
 * Cases: 0 ud2 -> #UD; 1 int3 -> #BP; 2 write to an unmapped user address -> #PF (U|W, not present, cr2); 3 divide by zero -> #DE;
 * 4 load through a non-canonical address -> #GP; 5 push with a NON-CANONICAL user rsp -> #SS (a bad rsp does not fault in the iretq,
 * it faults in ring 3 at the first stack access); 6 push with a KERNEL-HALF user rsp -> #PF with P|W|U, and the kernel memory it
 * pointed at must be unchanged (ring 3 cannot write supervisor pages); 7 set TF -> #DB from ring 3. TEST SCAFFOLDING: private PML4. */
#ifdef AX_USERFAULT_TEST
#include <stdint.h>
#include <ax/usermode.h>
#include <ax/gdt.h>
#include <ax/cpu.h>
#include <ax/printk.h>
#include <ax/serial.h>
#include <ax/usermode_testlib.h>
#include <ax/exception.h>

void ax_idt_init(void);
void ax_exceptions_init(void);
__attribute__((weak)) void *ax_mmio_map(uint64_t phys, size_t len) { (void)phys; (void)len; return 0; }

__asm__(
	".pushsection .rodata\n.global axuf_start\n.global axuf_end\naxuf_start:\n"
	"axuf_c0:	ud2\n"
	"axuf_c1:	int3\n	ud2\n"
	"axuf_c2:	movl $0x500000, %ebx\n	movq %rax, (%rbx)\n	ud2\n"
	"axuf_c3:	xorl %ecx, %ecx\n	movl $1, %eax\n	divl %ecx\n	ud2\n"
	"axuf_c4:	movabsq $0x0000800000000000, %rbx\n	movq (%rbx), %rax\n	ud2\n"
	"axuf_c5:	pushq %rax\n	ud2\n"
	"axuf_c6:	pushq %rax\n	ud2\n"
	"axuf_c7:	pushfq\n	orq $0x100, (%rsp)\n	popfq\n	nop\n	nop\n	ud2\n"
	"axuf_end:\n.popsection\n");
extern const uint8_t axuf_start[], axuf_end[], axuf_c0[], axuf_c1[], axuf_c2[], axuf_c3[], axuf_c4[], axuf_c5[], axuf_c6[], axuf_c7[];

static inline void outb_(uint16_t p, uint8_t v) { __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(p)); }
static inline uint64_t rdmsr_(uint32_t m) { uint32_t lo, hi; __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(m)); return ((uint64_t)hi << 32) | lo; }

static uint8_t kstack[16384] __attribute__((aligned(16)));
static volatile uint64_t canary[16] __attribute__((aligned(64)));

struct tcase { const uint8_t *code; uint64_t sp; unsigned vec; const char *name; };
static struct tcase cases[8];
#define NCASES 8
static struct { uint64_t vec, err, cr2, cs, rip, rsp; int gs_ok, if_clear, krsp_ok; } got[NCASES];
static volatile unsigned cur, hook_calls;
static uint64_t expected_gs, code_va;
static struct ax_testlib_space sp;

static void finish(void)
{
	int ok = (hook_calls == NCASES);
	for (unsigned i = 0; i < NCASES; i++) {
		/* case 5: hardware (KVM, measured on AMD) raises #SS(12); QEMU TCG raises #GP(13) for a non-canonical stack access (measured). Both are routed. */
		int vok = got[i].vec == cases[i].vec || (i == 5 && got[i].vec == 13);
		int c = vok && got[i].cs == AX_SEL_UCODE && got[i].gs_ok && got[i].if_clear && got[i].krsp_ok;
		if (i == 2) c = c && (got[i].err & 7) == 6 && got[i].cr2 == 0x500000;
		if (i == 5) c = c && got[i].err == 0;
		if (i == 6) c = c && (got[i].err & 7) == 7 && got[i].cr2 == (uint64_t)(uintptr_t)&canary[7];
		if (i == 4) c = c && got[i].err == 0;
		printk("AXV-TEST userfault case %u %s: vec=%lu err=0x%lx cr2=0x%lx cs=0x%lx rip=0x%lx rsp=0x%lx gs_ok=%d if_clear=%d krsp_ok=%d %s\n", i,
		       cases[i].name, got[i].vec, got[i].err, got[i].cr2, got[i].cs, got[i].rip, got[i].rsp, got[i].gs_ok, got[i].if_clear, got[i].krsp_ok, c ? "ok" : "BAD");
		ok &= c;
	}
	int cn = 1;
	for (unsigned i = 0; i < 16; i++) if (canary[i] != 0xA5A5A5A5A5A5A5A5ULL) cn = 0;
	printk("AXV-TEST userfault kernel memory under the kernel-half rsp %s\n", cn ? "unchanged" : "CHANGED");
	ok &= cn;
	printk("AXV-TEST %s userfault.ring3_faults_reach_hook\n", ok ? "PASS" : "FAIL");
	printk("AXV-TEST END userfault\n");
	outb_(0xf4, ok ? 0x10 : 0x11);
	for (;;) __asm__ volatile("cli; hlt");
}

#ifndef AX_USERFAULT_NOHOOK
int ax_exception_user_fault_hook(struct ax_regs *f, uint64_t vector, uint64_t err, uint64_t cr2)
{
	uint64_t rf, rsp_now;
	__asm__ volatile("pushfq\n\tpopq %0\n\tmovq %%rsp, %1" : "=r"(rf), "=r"(rsp_now));
	unsigned i = cur;
	if (i >= NCASES) return 0;
	got[i].vec = vector; got[i].err = err; got[i].cr2 = cr2; got[i].cs = f->cs; got[i].rip = f->rip; got[i].rsp = f->rsp;
	got[i].gs_ok = rdmsr_(0xC0000101u) == expected_gs;           /* swapgs ran on entry: GS_BASE is the per-CPU block */
	got[i].if_clear = !(rf & 0x200);                              /* interrupt gate: IF clear */
	got[i].krsp_ok = rsp_now >= 0xffff800000000000ULL;            /* running on the kernel stack, not the user rsp */
	hook_calls++;
	cur = i + 1;
	if (cur >= NCASES) finish();
	/* "kill the process, schedule away": start the next case; this never returns */
	ax_enter_user(code_va + (uint64_t)(cases[cur].code - axuf_start), cases[cur].sp);
	return 1;
}
#endif

void __wrap_kmain(void)
{
	serial_init();
	printk("Axiovarn kernel booted (user-fault hook test build)\n");
	printk("AXV-TEST BEGIN userfault\n");
	ax_gdt_init(); ax_idt_init(); ax_exceptions_init();
	if (ax_testlib_map_user(axuf_start, (size_t)(axuf_end - axuf_start), 1, &sp) != 0) {
		printk("AXV-TEST FAIL userfault.testlib_map\n");
		outb_(0xf4, 0x11);
	}
	code_va = sp.code_va;
	for (unsigned i = 0; i < 16; i++) canary[i] = 0xA5A5A5A5A5A5A5A5ULL;
	static const char *names[NCASES] = { "ud2", "int3", "pf-unmapped", "div0", "gp-noncanon", "ss-noncanon-rsp", "pf-kernel-rsp", "tf-db" };
	const uint8_t *codes[NCASES] = { axuf_c0, axuf_c1, axuf_c2, axuf_c3, axuf_c4, axuf_c5, axuf_c6, axuf_c7 };
	static const unsigned vecs[NCASES] = { 6, 3, 14, 0, 13, 12, 14, 1 };
	for (unsigned i = 0; i < NCASES; i++) { cases[i].code = codes[i]; cases[i].sp = sp.stack_top; cases[i].vec = vecs[i]; cases[i].name = names[i]; }
	cases[5].sp = 0x0000800000000008ULL;                      /* non-canonical: the push targets 0x800000000000 */
	cases[6].sp = (uint64_t)(uintptr_t)&canary[8];            /* a mapped supervisor page: the push targets &canary[7] */
	ax_usermode_init((uint64_t)(uintptr_t)(kstack + sizeof kstack));
	expected_gs = rdmsr_(0xC0000102u);
	printk("AXV-TEST entering ring 3 (case 0 %s)\n", cases[0].name);
	ax_enter_user(code_va + (uint64_t)(cases[0].code - axuf_start), cases[0].sp);
}
#endif
