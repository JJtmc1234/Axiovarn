/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * CPU exception handlers (vectors 0-31), register dump and ax_panic.
 * Owner: L04-W03.
 *
 * Panic output goes to COM1 first, through a private polled putc, so it
 * works before (or without) any serial driver. Called from W02's common
 * ISR entry as ax_exception_dispatch(); returning means iretq with the
 * possibly modified regs.
 */
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <ax/cpu.h>
#include <ax/exception.h>
#include <ax/log.h>
#include <ax/pf.h>
#include "arch_internal.h"

#define COM1 0x3F8

/* L03 console emergency writers (lock-free, no allocation). Weak so this builds without them.
 * The dump below ALSO writes COM1 itself (it must work before and without any console), so it
 * must not use a console path that writes the serial sink too: that doubled every character
 * ("AAXXIIOOVVAARRNN") once console_bringup attached a serial sink. ax_console_emergency_write_nonserial
 * skips serial sinks (framebuffer and others still get the text).
 * If the nonserial writer is absent (a console without it), the old writer is used: that is the
 * old behaviour, duplicate serial output included, and nothing here can tell whether a serial sink
 * is attached. */
extern void ax_console_emergency_write_nonserial(const char *s, size_t n)
	__attribute__((weak));
extern void ax_console_emergency_write(const char *s, size_t n)
	__attribute__((weak));

static void panic_putc(char c)
{
	if (ax_console_emergency_write_nonserial)
		ax_console_emergency_write_nonserial(&c, 1);
	else if (ax_console_emergency_write)
		ax_console_emergency_write(&c, 1);
	/* Bounded wait for THR empty so a dead UART cannot hang a panic. */
	for (int i = 0; i < 100000 && !(inb(COM1 + 5) & 0x20); i++)
		;
	outb(COM1, (uint8_t)c);
}

static void panic_puts(const char *s)
{
	for (; *s; s++) {
		if (*s == '\n')
			panic_putc('\r');
		panic_putc(*s);
	}
}

static void put_hex(uint64_t v, int digits)
{
	for (int i = digits - 1; i >= 0; i--)
		panic_putc("0123456789abcdef"[(v >> (i * 4)) & 0xf]);
}

static void put_dec(uint64_t v)
{
	char buf[21];
	int n = 0;

	do { buf[n++] = (char)('0' + v % 10); v /= 10; } while (v);
	while (n)
		panic_putc(buf[--n]);
}

/* Minimal printf: %s %c %d %u %x %p %%, with l/ll/z length modifiers. */
static void panic_vprintf(const char *f, va_list ap)
{
	for (; *f; f++) {
		if (*f != '%') {
			if (*f == '\n')
				panic_putc('\r');
			panic_putc(*f);
			continue;
		}
		f++;
		int lng = 0;
		while (*f == 'l' || *f == 'z') { lng = 1; f++; }
		switch (*f) {
		case 's': {
			const char *s = va_arg(ap, const char *);
			panic_puts(s ? s : "(null)");
			break;
		}
		case 'c':
			panic_putc((char)va_arg(ap, int));
			break;
		case 'd': {
			int64_t v = lng ? va_arg(ap, long) : va_arg(ap, int);
			uint64_t u = (uint64_t)v;
			if (v < 0) { panic_putc('-'); u = -u; }
			put_dec(u);
			break;
		}
		case 'u':
			put_dec(lng ? va_arg(ap, unsigned long) : va_arg(ap, unsigned));
			break;
		case 'x': {
			uint64_t v = lng ? va_arg(ap, unsigned long) : va_arg(ap, unsigned);
			int n = 1;
			while (n < 16 && (v >> (n * 4)))
				n++;
			put_hex(v, n);
			break;
		}
		case 'p':
			panic_puts("0x");
			put_hex((uint64_t)(uintptr_t)va_arg(ap, void *), 16);
			break;
		case '%':
			panic_putc('%');
			break;
		case '\0':
			return;
		default:
			panic_putc('%');
			panic_putc(*f);
			break;
		}
	}
}

static const char *const exc_names[32] = {
	"#DE Divide Error", "#DB Debug", "NMI Non-Maskable Interrupt",
	"#BP Breakpoint", "#OF Overflow", "#BR Bound Range Exceeded",
	"#UD Invalid Opcode", "#NM Device Not Available", "#DF Double Fault",
	"Coprocessor Segment Overrun", "#TS Invalid TSS",
	"#NP Segment Not Present", "#SS Stack-Segment Fault",
	"#GP General Protection Fault", "#PF Page Fault", "Reserved (15)",
	"#MF x87 Floating-Point", "#AC Alignment Check", "#MC Machine Check",
	"#XM SIMD Floating-Point", "#VE Virtualization Exception",
	"#CP Control Protection", "Reserved (22)", "Reserved (23)",
	"Reserved (24)", "Reserved (25)", "Reserved (26)", "Reserved (27)",
	"#HV Hypervisor Injection", "#VC VMM Communication",
	"#SX Security Exception", "Reserved (31)",
};

const char *ax_exception_name(unsigned vector)
{
	return vector < 32 ? exc_names[vector] : "Unknown";
}

static void reg_line(const char *a, uint64_t va, const char *b, uint64_t vb,
		     const char *c, uint64_t vc, const char *d, uint64_t vd)
{
	const char *n[4] = { a, b, c, d };
	uint64_t v[4] = { va, vb, vc, vd };

	for (int i = 0; i < 4; i++) {
		panic_puts(n[i]);
		panic_puts("=");
		put_hex(v[i], 16);
		panic_puts(i < 3 ? " " : "\n");
	}
}

void ax_dump_regs(const struct ax_regs *r)
{
	uint64_t cr0, cr2, cr3, cr4;

	__asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
	__asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
	__asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
	__asm__ volatile("mov %%cr4, %0" : "=r"(cr4));

	reg_line("RAX", r->rax, "RBX", r->rbx, "RCX", r->rcx, "RDX", r->rdx);
	reg_line("RSI", r->rsi, "RDI", r->rdi, "RBP", r->rbp, "RSP", r->rsp);
	reg_line("R8 ", r->r8,  "R9 ", r->r9,  "R10", r->r10, "R11", r->r11);
	reg_line("R12", r->r12, "R13", r->r13, "R14", r->r14, "R15", r->r15);
	reg_line("RIP", r->rip, "RFL", r->rflags, "CS ", r->cs, "SS ", r->ss);
	reg_line("CR0", cr0, "CR2", cr2, "CR3", cr3, "CR4", cr4);
	panic_puts("VEC=");
	put_dec(r->vector);
	panic_puts(" ERR=0x");
	put_hex(r->error_code, 16);
	panic_puts("\n");
}

static void dump_pf(const struct ax_regs *r)
{
	uint64_t cr2;
	uint64_t e = r->error_code;

	__asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
	panic_puts("page fault at 0x");
	put_hex(cr2, 16);
	panic_puts((e & 1) ? " (protection violation)" : " (page not present)");
	panic_puts((e & 2) ? ", write" : ", read");
	panic_puts((e & 4) ? ", user" : ", supervisor");
	if (e & 8)
		panic_puts(", reserved bit set");
	if (e & 16)
		panic_puts(", instruction fetch");
	panic_puts("\n");
}

static void dump_selector_error(const struct ax_regs *r)
{
	uint64_t e = r->error_code;
	static const char *const tbl[4] = { "GDT", "IDT", "LDT", "IDT" };

	if (!e)
		return;
	panic_puts("selector error code: table=");
	panic_puts(tbl[(e >> 1) & 3]);
	panic_puts(" index=");
	put_dec(e >> 3);
	panic_puts((e & 1) ? " (external)\n" : "\n");
}

static void dump_stack(const struct ax_regs *r)
{
	/* Raw top-of-stack words, only for kernel faults with a canonical rsp. */
	if ((r->cs & 3) || (r->rsp & 7) ||
	    ((r->rsp >> 47) != 0 && (r->rsp >> 47) != 0x1ffff))
		return;
	panic_puts("stack:\n");
	const uint64_t *sp = (const uint64_t *)r->rsp;
	for (int i = 0; i < 8; i++) {
		panic_puts("  ");
		put_hex((uint64_t)(uintptr_t)(sp + i), 16);
		panic_puts(": ");
		put_hex(sp[i], 16);
		panic_puts("\n");
	}
}

/* Panic nesting guard: a fault inside the panic path must not recurse. */
static volatile int panicking;

__attribute__((noreturn)) static void halt_forever(void)
{
	for (;;)
		__asm__ volatile("cli; hlt");
}

static void panic_begin(void)
{
	__asm__ volatile("cli");
	if (panicking) {
		panic_puts("\n*** PANIC inside panic path, halting ***\n");
		halt_forever();
	}
	panicking = 1;
	panic_puts("\n*** AXIOVARN KERNEL PANIC ***\n");
}

/* Dump to serial (and emergency console), then hand over to ax_panic()
 * (L06 panic.c, declared in ax/log.h) which halts. */
__attribute__((noreturn)) void ax_exception_panic(const struct ax_regs *r,
						  const char *fmt, ...)
{
	va_list ap;
	unsigned v = (unsigned)r->vector;

	panic_begin();
	va_start(ap, fmt);
	panic_vprintf(fmt, ap);
	va_end(ap);
	panic_puts("\n");
	ax_dump_regs(r);
	dump_stack(r);
	ax_panic("unrecoverable CPU exception %u (%s) at rip=%p", v,
		 ax_exception_name(v), (void *)r->rip);
}

static ax_exception_hook_fn hooks[32];

int ax_exception_set_hook(unsigned vector, ax_exception_hook_fn fn)
{
	if (vector >= 32)
		return -1;
	hooks[vector] = fn;
	return 0;
}

/* Called by the common ISR entry for vectors 0..31. */
void ax_exception_dispatch(struct ax_regs *r)
{
	unsigned v = (unsigned)r->vector;

	if (v >= 32)
		ax_exception_panic(r, "exception dispatch got bad vector %u", v);

	/* A registered hook (tests, future recovery code) may resolve it. */
	if (hooks[v] && hooks[v](r))
		return;

	switch (v) {
	case 3: /* #BP: report and resume after the int3. */
		panic_puts("[exception] #BP at rip=0x");
		put_hex(r->rip, 16);
		panic_puts("\n");
		return;
	case 14:
		if (ax_pf_handle(r))
			return;   /* handler or fixup resolved it */
		panic_begin();
		panic_puts("EXCEPTION #PF Page Fault\n");
		dump_pf(r);
		ax_dump_regs(r);
		dump_stack(r);
		ax_panic("unrecoverable #PF at rip=%p", (void *)r->rip);
	case 13:
	case 10:
	case 11:
	case 12:
		panic_begin();
		panic_puts("EXCEPTION ");
		panic_puts(exc_names[v]);
		panic_puts("\n");
		dump_selector_error(r);
		ax_dump_regs(r);
		dump_stack(r);
		ax_panic("unrecoverable %s at rip=%p", exc_names[v],
			 (void *)r->rip);
	default:
		ax_exception_panic(r, "EXCEPTION %s", exc_names[v]);
	}
}

/* Called by arch_init() after the IDT is loaded. The vector 0..31 gates
 * already point at W02's stubs, which call ax_exception_dispatch(); this
 * only resets handler state so a re-init is clean. */
void ax_exceptions_init(void)
{
	for (int i = 0; i < 32; i++)
		hooks[i] = 0;
	panicking = 0;
}
