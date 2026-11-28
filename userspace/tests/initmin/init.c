/* SPDX-License-Identifier: MIT */
/* Tiny freestanding first-boot /init. No libc, raw syscalls only.
 * Variant is chosen at build time: -DV_OK (init), -DV_FAULT (init_fault), -DV_EXIT7 (init_exit7).
 * Syscalls issued: write(1,...) and exit_group(); nothing else (the fault variant never reaches exit_group). */
static long sys3(long n, long a, long b, long c)
{
	long r;
	__asm__ volatile("syscall" : "=a"(r) : "0"(n), "D"(a), "S"(b), "d"(c) : "rcx", "r11", "memory");
	return r;
}

static const char msg[] = "init: hello\n";

__attribute__((noreturn, used, noinline)) static void run(void)
{
	sys3(1, 1, (long)msg, sizeof msg - 1);        /* write(1, "init: hello\n", 12) */
#if defined(V_FAULT)
	__asm__ volatile("movb $1, 0" ::: "memory");  /* store to NULL: #PF, no recovery */
#endif
#if defined(V_EXIT7)
	sys3(231, 7, 0, 0);                           /* exit_group(7) */
#else
	sys3(231, 0, 0, 0);                           /* exit_group(0) */
#endif
	for (;;) __asm__ volatile("hlt");             /* not reached; keeps noreturn honest */
}

__attribute__((naked, noreturn)) void _start(void)
{
	__asm__ volatile("and $-16, %rsp\n\tcall run");
}
