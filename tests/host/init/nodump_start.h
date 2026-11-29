/* SPDX-License-Identifier: MIT */
/* Force-included (-include) into the INIT_HOSTTEST build of userspace/init/init.c by tests/host/init/run.sh.
 * init-hosttest is freestanding (-nostdlib, own _start, no libc, no .init_array), so tests/common/ax_nodump.o
 * cannot be linked into it. This header does the same job with raw syscalls before init's real entry point runs:
 * _start (asm in init.c) calls the symbol c_start; we define that symbol here, make the process non-dumpable
 * (prctl PR_SET_DUMPABLE 0) and RLIMIT_CORE 0, verify with PR_GET_DUMPABLE, exit 70 if that did not work, then call
 * init's own function, renamed ax_init_orig_c_start by the macro below. x86-64 only (run.sh already requires it). */
#ifndef AX_INIT_NODUMP_START_H
#define AX_INIT_NODUMP_START_H
#ifdef INIT_HOSTTEST
static void ax_init_orig_c_start(unsigned long *sp) __attribute__((noreturn));
__attribute__((used, noreturn)) void c_start(unsigned long *sp)
{
	unsigned long lim[2] = { 0, 0 }, r;
	__asm__ volatile("syscall" : "=a"(r) : "0"(157UL), "D"(4UL), "S"(0UL), "d"(0UL), "r"(0UL) : "rcx", "r11", "memory");   /* prctl(PR_SET_DUMPABLE, 0) */
	__asm__ volatile("syscall" : "=a"(r) : "0"(160UL), "D"(4UL), "S"(lim) : "rcx", "r11", "memory");                        /* setrlimit(RLIMIT_CORE, {0,0}) */
	__asm__ volatile("syscall" : "=a"(r) : "0"(157UL), "D"(3UL), "S"(0UL), "d"(0UL) : "rcx", "r11", "memory");              /* prctl(PR_GET_DUMPABLE) */
	if (r != 0)
		for (;;) __asm__ volatile("syscall" : : "a"(231UL), "D"(70UL) : "rcx", "r11", "memory");                            /* exit_group(70) */
	ax_init_orig_c_start(sp);
}
#define c_start ax_init_orig_c_start
#endif
#endif
