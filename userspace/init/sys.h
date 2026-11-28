/* SPDX-License-Identifier: MIT */
/* Axiovarn init: raw syscall layer. x86-64. Numbers come from W01's ABI header. */
#ifndef AXV_INIT_SYS_H
#define AXV_INIT_SYS_H

typedef long           sl;
typedef unsigned long  ul;

#include <ax/syscall.h>   /* kernel/include/ax/syscall.h (W01): single source of numbers/errnos */
#define NR_read          AX_SYS_read
#define NR_write         AX_SYS_write
#define NR_open          AX_SYS_open
#define NR_close         AX_SYS_close
#define NR_ioctl         AX_SYS_ioctl
#define NR_dup2          AX_SYS_dup2
#define NR_nanosleep     AX_SYS_nanosleep
#define NR_fork          AX_SYS_fork
#define NR_execve        AX_SYS_execve
#define NR_exit          AX_SYS_exit
#define NR_wait4         AX_SYS_wait4
#define NR_setsid        AX_SYS_setsid
#define NR_clock_gettime AX_SYS_clock_gettime
#define NR_pipe2         AX_SYS_pipe2

#define O_RDWR     02
#define O_NOCTTY   0400
#define O_CLOEXEC  02000000
#define TIOCSCTTY  0x540E
#define EINTR      AX_EINTR
#define ECHILD     AX_ECHILD

#define WIFEXITED(s)   (((s) & 0x7f) == 0)
#define WEXITSTATUS(s) (((s) >> 8) & 0xff)
#define WTERMSIG(s)    ((s) & 0x7f)

static inline sl sc4(sl n, sl a, sl b, sl c, sl d)
{
	sl r;
	register sl r10 __asm__("r10") = d;
	__asm__ volatile("syscall" : "=a"(r)
		: "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10)
		: "rcx", "r11", "memory");
	return r; /* -errno on failure */
}
#define sc3(n,a,b,c) sc4(n,a,b,c,0)

struct ts { sl sec; sl nsec; };

#endif
