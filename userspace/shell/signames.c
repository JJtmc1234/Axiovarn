/* SPDX-License-Identifier: MIT */
/* signames.c for Axiovarn dash: original, hand-written replacement for the
 * build-time generated file (avoids running Bash's GPL mksignames.c).
 * Provides signal_names[], indexed by signal number; 0 is "EXIT".
 * Names come from <signal.h> macros, so the array matches the libc in use. */
#include <signal.h>
#include <stddef.h>

#ifndef NSIG
#define NSIG 65
#endif

#define S(n) [SIG##n] = #n

char *signal_names[2 * NSIG + 3] = {
	[0] = "EXIT",
#ifdef SIGHUP
	S(HUP),
#endif
#ifdef SIGINT
	S(INT),
#endif
#ifdef SIGQUIT
	S(QUIT),
#endif
#ifdef SIGILL
	S(ILL),
#endif
#ifdef SIGTRAP
	S(TRAP),
#endif
#ifdef SIGABRT
	S(ABRT),
#endif
#ifdef SIGBUS
	S(BUS),
#endif
#ifdef SIGFPE
	S(FPE),
#endif
#ifdef SIGKILL
	S(KILL),
#endif
#ifdef SIGUSR1
	S(USR1),
#endif
#ifdef SIGSEGV
	S(SEGV),
#endif
#ifdef SIGUSR2
	S(USR2),
#endif
#ifdef SIGPIPE
	S(PIPE),
#endif
#ifdef SIGALRM
	S(ALRM),
#endif
#ifdef SIGTERM
	S(TERM),
#endif
#ifdef SIGSTKFLT
	S(STKFLT),
#endif
#ifdef SIGCHLD
	S(CHLD),
#endif
#ifdef SIGCONT
	S(CONT),
#endif
#ifdef SIGSTOP
	S(STOP),
#endif
#ifdef SIGTSTP
	S(TSTP),
#endif
#ifdef SIGTTIN
	S(TTIN),
#endif
#ifdef SIGTTOU
	S(TTOU),
#endif
#ifdef SIGURG
	S(URG),
#endif
#ifdef SIGXCPU
	S(XCPU),
#endif
#ifdef SIGXFSZ
	S(XFSZ),
#endif
#ifdef SIGVTALRM
	S(VTALRM),
#endif
#ifdef SIGPROF
	S(PROF),
#endif
#ifdef SIGWINCH
	S(WINCH),
#endif
#ifdef SIGIO
	S(IO),
#endif
#ifdef SIGPWR
	S(PWR),
#endif
#ifdef SIGSYS
	S(SYS),
#endif
#if NSIG > 32 /* Linux real-time range: name every slot so dash never sees NULL (kill -l, trap) */
	[32] = "RT32",
	[33] = "RT33",
	[34] = "RT34",
	[35] = "RT35",
	[36] = "RT36",
	[37] = "RT37",
	[38] = "RT38",
	[39] = "RT39",
	[40] = "RT40",
	[41] = "RT41",
	[42] = "RT42",
	[43] = "RT43",
	[44] = "RT44",
	[45] = "RT45",
	[46] = "RT46",
	[47] = "RT47",
	[48] = "RT48",
	[49] = "RT49",
	[50] = "RT50",
	[51] = "RT51",
	[52] = "RT52",
	[53] = "RT53",
	[54] = "RT54",
	[55] = "RT55",
	[56] = "RT56",
	[57] = "RT57",
	[58] = "RT58",
	[59] = "RT59",
	[60] = "RT60",
	[61] = "RT61",
	[62] = "RT62",
	[63] = "RT63",
	[64] = "RT64",
#endif
};
