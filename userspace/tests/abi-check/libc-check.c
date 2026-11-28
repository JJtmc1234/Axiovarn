/* SPDX-License-Identifier: MIT */
/* Checks against glibc headers (separate TU: libc and kernel uapi headers clash). Run as a program:
 * dev_t macros vs <sys/sysmacros.h> over a table; ENOTSUP alias vs <errno.h>. Output AXV-TEST. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdint.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <stddef.h>
#include <sys/mount.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <poll.h>
#include <sys/select.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <time.h>
#include <sys/random.h>
#include <sys/mman.h>
#include <dirent.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <sys/times.h>
#include <termios.h>
#include <sys/ioctl.h>
#include <signal.h>

#include <sys/types.h>
#include <sys/sysmacros.h>
#include <ax/syscall.h>
#include <ax/abi_types.h>

#ifdef AX_NEG /* negative control: a deliberately wrong minor (drops the high bits); must make the run fail */
#undef AX_MINOR
#define AX_MINOR(d) ((uint32_t)((uint64_t)(d) & 0xffULL))
#endif

/* Open flags vs glibc <fcntl.h> (same values as the kernel on x86-64), seek whence vs <unistd.h>. */
_Static_assert(AX_SEEK_SET == SEEK_SET && AX_SEEK_CUR == SEEK_CUR && AX_SEEK_END == SEEK_END, "AX_SEEK_*");
_Static_assert(AX_O_DIRECT == O_DIRECT && AX_O_NOFOLLOW == O_NOFOLLOW && AX_O_NOATIME == O_NOATIME &&
               AX_O_PATH == O_PATH && AX_O_TMPFILE == O_TMPFILE && AX_O_SYNC == O_SYNC &&
               AX_O_DSYNC == O_DSYNC && AX_O_NOCTTY == O_NOCTTY && AX_O_ACCMODE == O_ACCMODE &&
               AX_O_DIRECTORY == O_DIRECTORY && AX_O_CLOEXEC == O_CLOEXEC && AX_O_NONBLOCK == O_NONBLOCK,
               "AX_O_* vs glibc fcntl.h");

/* tty/signal constants vs glibc */
_Static_assert((unsigned long)AX_TCGETS == (unsigned long)(TCGETS), "AX_TCGETS vs glibc");
_Static_assert((unsigned long)AX_TCSETS == (unsigned long)(TCSETS), "AX_TCSETS vs glibc");
_Static_assert((unsigned long)AX_TCSETSW == (unsigned long)(TCSETSW), "AX_TCSETSW vs glibc");
_Static_assert((unsigned long)AX_TCSETSF == (unsigned long)(TCSETSF), "AX_TCSETSF vs glibc");
_Static_assert((unsigned long)AX_TIOCSCTTY == (unsigned long)(TIOCSCTTY), "AX_TIOCSCTTY vs glibc");
_Static_assert((unsigned long)AX_TIOCGPGRP == (unsigned long)(TIOCGPGRP), "AX_TIOCGPGRP vs glibc");
_Static_assert((unsigned long)AX_TIOCSPGRP == (unsigned long)(TIOCSPGRP), "AX_TIOCSPGRP vs glibc");
_Static_assert((unsigned long)AX_TIOCGWINSZ == (unsigned long)(TIOCGWINSZ), "AX_TIOCGWINSZ vs glibc");
_Static_assert((unsigned long)AX_TIOCSWINSZ == (unsigned long)(TIOCSWINSZ), "AX_TIOCSWINSZ vs glibc");
_Static_assert((unsigned long)AX_FIONREAD == (unsigned long)(FIONREAD), "AX_FIONREAD vs glibc");
_Static_assert((unsigned long)AX_TIOCNOTTY == (unsigned long)(TIOCNOTTY), "AX_TIOCNOTTY vs glibc");
_Static_assert((unsigned long)AX_TIOCGSID == (unsigned long)(TIOCGSID), "AX_TIOCGSID vs glibc");
_Static_assert((unsigned long)AX_IGNBRK == (unsigned long)(IGNBRK), "AX_IGNBRK vs glibc");
_Static_assert((unsigned long)AX_BRKINT == (unsigned long)(BRKINT), "AX_BRKINT vs glibc");
_Static_assert((unsigned long)AX_IGNPAR == (unsigned long)(IGNPAR), "AX_IGNPAR vs glibc");
_Static_assert((unsigned long)AX_PARMRK == (unsigned long)(PARMRK), "AX_PARMRK vs glibc");
_Static_assert((unsigned long)AX_INPCK == (unsigned long)(INPCK), "AX_INPCK vs glibc");
_Static_assert((unsigned long)AX_ISTRIP == (unsigned long)(ISTRIP), "AX_ISTRIP vs glibc");
_Static_assert((unsigned long)AX_INLCR == (unsigned long)(INLCR), "AX_INLCR vs glibc");
_Static_assert((unsigned long)AX_IGNCR == (unsigned long)(IGNCR), "AX_IGNCR vs glibc");
_Static_assert((unsigned long)AX_ICRNL == (unsigned long)(ICRNL), "AX_ICRNL vs glibc");
_Static_assert((unsigned long)AX_IUCLC == (unsigned long)(IUCLC), "AX_IUCLC vs glibc");
_Static_assert((unsigned long)AX_IXON == (unsigned long)(IXON), "AX_IXON vs glibc");
_Static_assert((unsigned long)AX_IXANY == (unsigned long)(IXANY), "AX_IXANY vs glibc");
_Static_assert((unsigned long)AX_IXOFF == (unsigned long)(IXOFF), "AX_IXOFF vs glibc");
_Static_assert((unsigned long)AX_IMAXBEL == (unsigned long)(IMAXBEL), "AX_IMAXBEL vs glibc");
_Static_assert((unsigned long)AX_IUTF8 == (unsigned long)(IUTF8), "AX_IUTF8 vs glibc");
_Static_assert((unsigned long)AX_OPOST == (unsigned long)(OPOST), "AX_OPOST vs glibc");
_Static_assert((unsigned long)AX_OLCUC == (unsigned long)(OLCUC), "AX_OLCUC vs glibc");
_Static_assert((unsigned long)AX_ONLCR == (unsigned long)(ONLCR), "AX_ONLCR vs glibc");
_Static_assert((unsigned long)AX_OCRNL == (unsigned long)(OCRNL), "AX_OCRNL vs glibc");
_Static_assert((unsigned long)AX_ONOCR == (unsigned long)(ONOCR), "AX_ONOCR vs glibc");
_Static_assert((unsigned long)AX_ONLRET == (unsigned long)(ONLRET), "AX_ONLRET vs glibc");
_Static_assert((unsigned long)AX_OFILL == (unsigned long)(OFILL), "AX_OFILL vs glibc");
_Static_assert((unsigned long)AX_OFDEL == (unsigned long)(OFDEL), "AX_OFDEL vs glibc");
_Static_assert((unsigned long)AX_CSIZE == (unsigned long)(CSIZE), "AX_CSIZE vs glibc");
_Static_assert((unsigned long)AX_CS5 == (unsigned long)(CS5), "AX_CS5 vs glibc");
_Static_assert((unsigned long)AX_CS6 == (unsigned long)(CS6), "AX_CS6 vs glibc");
_Static_assert((unsigned long)AX_CS7 == (unsigned long)(CS7), "AX_CS7 vs glibc");
_Static_assert((unsigned long)AX_CS8 == (unsigned long)(CS8), "AX_CS8 vs glibc");
_Static_assert((unsigned long)AX_CSTOPB == (unsigned long)(CSTOPB), "AX_CSTOPB vs glibc");
_Static_assert((unsigned long)AX_CREAD == (unsigned long)(CREAD), "AX_CREAD vs glibc");
_Static_assert((unsigned long)AX_PARENB == (unsigned long)(PARENB), "AX_PARENB vs glibc");
_Static_assert((unsigned long)AX_PARODD == (unsigned long)(PARODD), "AX_PARODD vs glibc");
_Static_assert((unsigned long)AX_HUPCL == (unsigned long)(HUPCL), "AX_HUPCL vs glibc");
_Static_assert((unsigned long)AX_CLOCAL == (unsigned long)(CLOCAL), "AX_CLOCAL vs glibc");
_Static_assert((unsigned long)AX_CBAUD == (unsigned long)(CBAUD), "AX_CBAUD vs glibc");
_Static_assert((unsigned long)AX_B0 == (unsigned long)(B0), "AX_B0 vs glibc");
_Static_assert((unsigned long)AX_ISIG == (unsigned long)(ISIG), "AX_ISIG vs glibc");
_Static_assert((unsigned long)AX_ICANON == (unsigned long)(ICANON), "AX_ICANON vs glibc");
_Static_assert((unsigned long)AX_XCASE == (unsigned long)(XCASE), "AX_XCASE vs glibc");
_Static_assert((unsigned long)AX_ECHO == (unsigned long)(ECHO), "AX_ECHO vs glibc");
_Static_assert((unsigned long)AX_ECHOE == (unsigned long)(ECHOE), "AX_ECHOE vs glibc");
_Static_assert((unsigned long)AX_ECHOK == (unsigned long)(ECHOK), "AX_ECHOK vs glibc");
_Static_assert((unsigned long)AX_ECHONL == (unsigned long)(ECHONL), "AX_ECHONL vs glibc");
_Static_assert((unsigned long)AX_NOFLSH == (unsigned long)(NOFLSH), "AX_NOFLSH vs glibc");
_Static_assert((unsigned long)AX_TOSTOP == (unsigned long)(TOSTOP), "AX_TOSTOP vs glibc");
_Static_assert((unsigned long)AX_ECHOCTL == (unsigned long)(ECHOCTL), "AX_ECHOCTL vs glibc");
_Static_assert((unsigned long)AX_ECHOPRT == (unsigned long)(ECHOPRT), "AX_ECHOPRT vs glibc");
_Static_assert((unsigned long)AX_ECHOKE == (unsigned long)(ECHOKE), "AX_ECHOKE vs glibc");
_Static_assert((unsigned long)AX_FLUSHO == (unsigned long)(FLUSHO), "AX_FLUSHO vs glibc");
_Static_assert((unsigned long)AX_PENDIN == (unsigned long)(PENDIN), "AX_PENDIN vs glibc");
_Static_assert((unsigned long)AX_IEXTEN == (unsigned long)(IEXTEN), "AX_IEXTEN vs glibc");
_Static_assert((unsigned long)AX_EXTPROC == (unsigned long)(EXTPROC), "AX_EXTPROC vs glibc");
_Static_assert((unsigned long)AX_VINTR == (unsigned long)(VINTR), "AX_VINTR vs glibc");
_Static_assert((unsigned long)AX_VQUIT == (unsigned long)(VQUIT), "AX_VQUIT vs glibc");
_Static_assert((unsigned long)AX_VERASE == (unsigned long)(VERASE), "AX_VERASE vs glibc");
_Static_assert((unsigned long)AX_VKILL == (unsigned long)(VKILL), "AX_VKILL vs glibc");
_Static_assert((unsigned long)AX_VEOF == (unsigned long)(VEOF), "AX_VEOF vs glibc");
_Static_assert((unsigned long)AX_VTIME == (unsigned long)(VTIME), "AX_VTIME vs glibc");
_Static_assert((unsigned long)AX_VMIN == (unsigned long)(VMIN), "AX_VMIN vs glibc");
_Static_assert((unsigned long)AX_VSWTC == (unsigned long)(VSWTC), "AX_VSWTC vs glibc");
_Static_assert((unsigned long)AX_VSTART == (unsigned long)(VSTART), "AX_VSTART vs glibc");
_Static_assert((unsigned long)AX_VSTOP == (unsigned long)(VSTOP), "AX_VSTOP vs glibc");
_Static_assert((unsigned long)AX_VSUSP == (unsigned long)(VSUSP), "AX_VSUSP vs glibc");
_Static_assert((unsigned long)AX_VEOL == (unsigned long)(VEOL), "AX_VEOL vs glibc");
_Static_assert((unsigned long)AX_VREPRINT == (unsigned long)(VREPRINT), "AX_VREPRINT vs glibc");
_Static_assert((unsigned long)AX_VDISCARD == (unsigned long)(VDISCARD), "AX_VDISCARD vs glibc");
_Static_assert((unsigned long)AX_VWERASE == (unsigned long)(VWERASE), "AX_VWERASE vs glibc");
_Static_assert((unsigned long)AX_VLNEXT == (unsigned long)(VLNEXT), "AX_VLNEXT vs glibc");
_Static_assert((unsigned long)AX_VEOL2 == (unsigned long)(VEOL2), "AX_VEOL2 vs glibc");
_Static_assert((unsigned long)AX_SIGHUP == (unsigned long)(SIGHUP), "AX_SIGHUP vs glibc");
_Static_assert((unsigned long)AX_SIGINT == (unsigned long)(SIGINT), "AX_SIGINT vs glibc");
_Static_assert((unsigned long)AX_SIGQUIT == (unsigned long)(SIGQUIT), "AX_SIGQUIT vs glibc");
_Static_assert((unsigned long)AX_SIGILL == (unsigned long)(SIGILL), "AX_SIGILL vs glibc");
_Static_assert((unsigned long)AX_SIGTRAP == (unsigned long)(SIGTRAP), "AX_SIGTRAP vs glibc");
_Static_assert((unsigned long)AX_SIGABRT == (unsigned long)(SIGABRT), "AX_SIGABRT vs glibc");
_Static_assert((unsigned long)AX_SIGBUS == (unsigned long)(SIGBUS), "AX_SIGBUS vs glibc");
_Static_assert((unsigned long)AX_SIGFPE == (unsigned long)(SIGFPE), "AX_SIGFPE vs glibc");
_Static_assert((unsigned long)AX_SIGKILL == (unsigned long)(SIGKILL), "AX_SIGKILL vs glibc");
_Static_assert((unsigned long)AX_SIGUSR1 == (unsigned long)(SIGUSR1), "AX_SIGUSR1 vs glibc");
_Static_assert((unsigned long)AX_SIGSEGV == (unsigned long)(SIGSEGV), "AX_SIGSEGV vs glibc");
_Static_assert((unsigned long)AX_SIGUSR2 == (unsigned long)(SIGUSR2), "AX_SIGUSR2 vs glibc");
_Static_assert((unsigned long)AX_SIGPIPE == (unsigned long)(SIGPIPE), "AX_SIGPIPE vs glibc");
_Static_assert((unsigned long)AX_SIGALRM == (unsigned long)(SIGALRM), "AX_SIGALRM vs glibc");
_Static_assert((unsigned long)AX_SIGTERM == (unsigned long)(SIGTERM), "AX_SIGTERM vs glibc");
_Static_assert((unsigned long)AX_SIGSTKFLT == (unsigned long)(SIGSTKFLT), "AX_SIGSTKFLT vs glibc");
_Static_assert((unsigned long)AX_SIGCHLD == (unsigned long)(SIGCHLD), "AX_SIGCHLD vs glibc");
_Static_assert((unsigned long)AX_SIGCONT == (unsigned long)(SIGCONT), "AX_SIGCONT vs glibc");
_Static_assert((unsigned long)AX_SIGSTOP == (unsigned long)(SIGSTOP), "AX_SIGSTOP vs glibc");
_Static_assert((unsigned long)AX_SIGTSTP == (unsigned long)(SIGTSTP), "AX_SIGTSTP vs glibc");
_Static_assert((unsigned long)AX_SIGTTIN == (unsigned long)(SIGTTIN), "AX_SIGTTIN vs glibc");
_Static_assert((unsigned long)AX_SIGTTOU == (unsigned long)(SIGTTOU), "AX_SIGTTOU vs glibc");
_Static_assert((unsigned long)AX_SIGURG == (unsigned long)(SIGURG), "AX_SIGURG vs glibc");
_Static_assert((unsigned long)AX_SIGXCPU == (unsigned long)(SIGXCPU), "AX_SIGXCPU vs glibc");
_Static_assert((unsigned long)AX_SIGXFSZ == (unsigned long)(SIGXFSZ), "AX_SIGXFSZ vs glibc");
_Static_assert((unsigned long)AX_SIGVTALRM == (unsigned long)(SIGVTALRM), "AX_SIGVTALRM vs glibc");
_Static_assert((unsigned long)AX_SIGPROF == (unsigned long)(SIGPROF), "AX_SIGPROF vs glibc");
_Static_assert((unsigned long)AX_SIGWINCH == (unsigned long)(SIGWINCH), "AX_SIGWINCH vs glibc");
_Static_assert((unsigned long)AX_SIGIO == (unsigned long)(SIGIO), "AX_SIGIO vs glibc");
_Static_assert((unsigned long)AX_SIGPWR == (unsigned long)(SIGPWR), "AX_SIGPWR vs glibc");
_Static_assert((unsigned long)AX_SIGSYS == (unsigned long)(SIGSYS), "AX_SIGSYS vs glibc");
_Static_assert((unsigned long)AX_SA_NOCLDSTOP == (unsigned long)(SA_NOCLDSTOP), "AX_SA_NOCLDSTOP vs glibc");
_Static_assert((unsigned long)AX_SA_NOCLDWAIT == (unsigned long)(SA_NOCLDWAIT), "AX_SA_NOCLDWAIT vs glibc");
_Static_assert((unsigned long)AX_SA_SIGINFO == (unsigned long)(SA_SIGINFO), "AX_SA_SIGINFO vs glibc");
_Static_assert((unsigned long)AX_SA_ONSTACK == (unsigned long)(SA_ONSTACK), "AX_SA_ONSTACK vs glibc");
_Static_assert((unsigned long)AX_SA_RESTART == (unsigned long)(SA_RESTART), "AX_SA_RESTART vs glibc");
_Static_assert((unsigned long)AX_SA_NODEFER == (unsigned long)(SA_NODEFER), "AX_SA_NODEFER vs glibc");
_Static_assert((unsigned long)AX_SA_RESETHAND == (unsigned long)(SA_RESETHAND), "AX_SA_RESETHAND vs glibc");
_Static_assert((unsigned long)AX_SIG_BLOCK == (unsigned long)(SIG_BLOCK), "AX_SIG_BLOCK vs glibc");
_Static_assert((unsigned long)AX_SIG_UNBLOCK == (unsigned long)(SIG_UNBLOCK), "AX_SIG_UNBLOCK vs glibc");
_Static_assert((unsigned long)AX_SIG_SETMASK == (unsigned long)(SIG_SETMASK), "AX_SIG_SETMASK vs glibc");

/* mount / statfs vs glibc */
_Static_assert(AX_MS_RDONLY == MS_RDONLY, "AX_MS_RDONLY vs glibc");
_Static_assert(AX_MS_NOSUID == MS_NOSUID, "AX_MS_NOSUID vs glibc");
_Static_assert(AX_MS_NODEV == MS_NODEV, "AX_MS_NODEV vs glibc");
_Static_assert(AX_MS_NOEXEC == MS_NOEXEC, "AX_MS_NOEXEC vs glibc");
_Static_assert(AX_MS_SYNCHRONOUS == MS_SYNCHRONOUS, "AX_MS_SYNCHRONOUS vs glibc");
_Static_assert(AX_MS_REMOUNT == MS_REMOUNT, "AX_MS_REMOUNT vs glibc");
_Static_assert(AX_MS_MANDLOCK == MS_MANDLOCK, "AX_MS_MANDLOCK vs glibc");
_Static_assert(AX_MS_DIRSYNC == MS_DIRSYNC, "AX_MS_DIRSYNC vs glibc");
_Static_assert(AX_MS_NOSYMFOLLOW == MS_NOSYMFOLLOW, "AX_MS_NOSYMFOLLOW vs glibc");
_Static_assert(AX_MS_NOATIME == MS_NOATIME, "AX_MS_NOATIME vs glibc");
_Static_assert(AX_MS_NODIRATIME == MS_NODIRATIME, "AX_MS_NODIRATIME vs glibc");
_Static_assert(AX_MS_BIND == MS_BIND, "AX_MS_BIND vs glibc");
_Static_assert(AX_MS_MOVE == MS_MOVE, "AX_MS_MOVE vs glibc");
_Static_assert(AX_MS_REC == MS_REC, "AX_MS_REC vs glibc");
_Static_assert(AX_MS_SILENT == MS_SILENT, "AX_MS_SILENT vs glibc");
_Static_assert(AX_MS_RELATIME == MS_RELATIME, "AX_MS_RELATIME vs glibc");
_Static_assert(AX_MS_STRICTATIME == MS_STRICTATIME, "AX_MS_STRICTATIME vs glibc");
_Static_assert(AX_MNT_FORCE == MNT_FORCE, "AX_MNT_FORCE vs glibc");
_Static_assert(AX_MNT_DETACH == MNT_DETACH, "AX_MNT_DETACH vs glibc");
_Static_assert(AX_MNT_EXPIRE == MNT_EXPIRE, "AX_MNT_EXPIRE vs glibc");
_Static_assert(AX_UMOUNT_NOFOLLOW == UMOUNT_NOFOLLOW, "AX_UMOUNT_NOFOLLOW vs glibc");
_Static_assert(AX_ST_RDONLY == ST_RDONLY, "AX_ST_RDONLY vs glibc");
_Static_assert(AX_ST_NOSUID == ST_NOSUID, "AX_ST_NOSUID vs glibc");
_Static_assert(AX_ST_NODEV == ST_NODEV, "AX_ST_NODEV vs glibc");
_Static_assert(AX_ST_NOEXEC == ST_NOEXEC, "AX_ST_NOEXEC vs glibc");
_Static_assert(AX_ST_SYNCHRONOUS == ST_SYNCHRONOUS, "AX_ST_SYNCHRONOUS vs glibc");
_Static_assert(AX_ST_MANDLOCK == ST_MANDLOCK, "AX_ST_MANDLOCK vs glibc");
_Static_assert(AX_ST_WRITE == ST_WRITE, "AX_ST_WRITE vs glibc");
_Static_assert(AX_ST_APPEND == ST_APPEND, "AX_ST_APPEND vs glibc");
_Static_assert(AX_ST_IMMUTABLE == ST_IMMUTABLE, "AX_ST_IMMUTABLE vs glibc");
_Static_assert(AX_ST_NOATIME == ST_NOATIME, "AX_ST_NOATIME vs glibc");
_Static_assert(AX_ST_NODIRATIME == ST_NODIRATIME, "AX_ST_NODIRATIME vs glibc");
_Static_assert(AX_ST_RELATIME == ST_RELATIME, "AX_ST_RELATIME vs glibc");
_Static_assert(AX_ST_NOSYMFOLLOW == ST_NOSYMFOLLOW, "AX_ST_NOSYMFOLLOW vs glibc");
_Static_assert(sizeof(struct ax_statfs) == sizeof(struct statfs) && sizeof(struct ax_statfs) == 120, "statfs size vs glibc");
_Static_assert(offsetof(struct ax_statfs, f_type) == offsetof(struct statfs, f_type) && sizeof(((struct ax_statfs *)0)->f_type) == sizeof(((struct statfs *)0)->f_type), "ax_statfs.f_type vs glibc");
_Static_assert(offsetof(struct ax_statfs, f_bsize) == offsetof(struct statfs, f_bsize) && sizeof(((struct ax_statfs *)0)->f_bsize) == sizeof(((struct statfs *)0)->f_bsize), "ax_statfs.f_bsize vs glibc");
_Static_assert(offsetof(struct ax_statfs, f_blocks) == offsetof(struct statfs, f_blocks) && sizeof(((struct ax_statfs *)0)->f_blocks) == sizeof(((struct statfs *)0)->f_blocks), "ax_statfs.f_blocks vs glibc");
_Static_assert(offsetof(struct ax_statfs, f_bfree) == offsetof(struct statfs, f_bfree) && sizeof(((struct ax_statfs *)0)->f_bfree) == sizeof(((struct statfs *)0)->f_bfree), "ax_statfs.f_bfree vs glibc");
_Static_assert(offsetof(struct ax_statfs, f_bavail) == offsetof(struct statfs, f_bavail) && sizeof(((struct ax_statfs *)0)->f_bavail) == sizeof(((struct statfs *)0)->f_bavail), "ax_statfs.f_bavail vs glibc");
_Static_assert(offsetof(struct ax_statfs, f_files) == offsetof(struct statfs, f_files) && sizeof(((struct ax_statfs *)0)->f_files) == sizeof(((struct statfs *)0)->f_files), "ax_statfs.f_files vs glibc");
_Static_assert(offsetof(struct ax_statfs, f_ffree) == offsetof(struct statfs, f_ffree) && sizeof(((struct ax_statfs *)0)->f_ffree) == sizeof(((struct statfs *)0)->f_ffree), "ax_statfs.f_ffree vs glibc");
_Static_assert(offsetof(struct ax_statfs, f_fsid) == offsetof(struct statfs, f_fsid) && sizeof(((struct ax_statfs *)0)->f_fsid) == sizeof(((struct statfs *)0)->f_fsid), "ax_statfs.f_fsid vs glibc");
_Static_assert(offsetof(struct ax_statfs, f_namelen) == offsetof(struct statfs, f_namelen) && sizeof(((struct ax_statfs *)0)->f_namelen) == sizeof(((struct statfs *)0)->f_namelen), "ax_statfs.f_namelen vs glibc");
_Static_assert(offsetof(struct ax_statfs, f_frsize) == offsetof(struct statfs, f_frsize) && sizeof(((struct ax_statfs *)0)->f_frsize) == sizeof(((struct statfs *)0)->f_frsize), "ax_statfs.f_frsize vs glibc");
_Static_assert(offsetof(struct ax_statfs, f_flags) == offsetof(struct statfs, f_flags) && sizeof(((struct ax_statfs *)0)->f_flags) == sizeof(((struct statfs *)0)->f_flags), "ax_statfs.f_flags vs glibc");
_Static_assert(offsetof(struct ax_statfs, f_spare) == offsetof(struct statfs, f_spare) && sizeof(((struct ax_statfs *)0)->f_spare) == sizeof(((struct statfs *)0)->f_spare), "ax_statfs.f_spare vs glibc");

/* poll / select / rusage / clocks / getrandom vs glibc */
_Static_assert(sizeof(struct ax_pollfd) == sizeof(struct pollfd), "pollfd size vs glibc");
_Static_assert(offsetof(struct ax_pollfd, fd) == offsetof(struct pollfd, fd) && offsetof(struct ax_pollfd, events) == offsetof(struct pollfd, events) &&
               offsetof(struct ax_pollfd, revents) == offsetof(struct pollfd, revents), "ax_pollfd offsets vs glibc");
_Static_assert(sizeof(ax_fd_set) == sizeof(fd_set) && AX_FD_SETSIZE == FD_SETSIZE, "fd_set vs glibc");
_Static_assert(sizeof(struct ax_rusage) == sizeof(struct rusage), "rusage size vs glibc");
_Static_assert(offsetof(struct ax_rusage, ru_stime) == offsetof(struct rusage, ru_stime) && offsetof(struct ax_rusage, ru_maxrss) == offsetof(struct rusage, ru_maxrss) &&
               offsetof(struct ax_rusage, ru_minflt) == offsetof(struct rusage, ru_minflt) && offsetof(struct ax_rusage, ru_nivcsw) == offsetof(struct rusage, ru_nivcsw), "ax_rusage offsets vs glibc");
_Static_assert(sizeof(struct ax_timezone) == sizeof(struct timezone), "timezone vs glibc");
_Static_assert(AX_POLLIN == POLLIN, "AX_POLLIN vs glibc");
_Static_assert(AX_POLLPRI == POLLPRI, "AX_POLLPRI vs glibc");
_Static_assert(AX_POLLOUT == POLLOUT, "AX_POLLOUT vs glibc");
_Static_assert(AX_POLLERR == POLLERR, "AX_POLLERR vs glibc");
_Static_assert(AX_POLLHUP == POLLHUP, "AX_POLLHUP vs glibc");
_Static_assert(AX_POLLNVAL == POLLNVAL, "AX_POLLNVAL vs glibc");
_Static_assert(AX_POLLRDNORM == POLLRDNORM, "AX_POLLRDNORM vs glibc");
_Static_assert(AX_POLLRDBAND == POLLRDBAND, "AX_POLLRDBAND vs glibc");
_Static_assert(AX_POLLWRNORM == POLLWRNORM, "AX_POLLWRNORM vs glibc");
_Static_assert(AX_POLLWRBAND == POLLWRBAND, "AX_POLLWRBAND vs glibc");
_Static_assert(AX_POLLRDHUP == POLLRDHUP, "AX_POLLRDHUP vs glibc");
_Static_assert(AX_CLOCK_REALTIME == CLOCK_REALTIME, "AX_CLOCK_REALTIME vs glibc");
_Static_assert(AX_CLOCK_MONOTONIC == CLOCK_MONOTONIC, "AX_CLOCK_MONOTONIC vs glibc");
_Static_assert(AX_CLOCK_PROCESS_CPUTIME_ID == CLOCK_PROCESS_CPUTIME_ID, "AX_CLOCK_PROCESS_CPUTIME_ID vs glibc");
_Static_assert(AX_CLOCK_THREAD_CPUTIME_ID == CLOCK_THREAD_CPUTIME_ID, "AX_CLOCK_THREAD_CPUTIME_ID vs glibc");
_Static_assert(AX_CLOCK_MONOTONIC_RAW == CLOCK_MONOTONIC_RAW, "AX_CLOCK_MONOTONIC_RAW vs glibc");
_Static_assert(AX_CLOCK_REALTIME_COARSE == CLOCK_REALTIME_COARSE, "AX_CLOCK_REALTIME_COARSE vs glibc");
_Static_assert(AX_CLOCK_MONOTONIC_COARSE == CLOCK_MONOTONIC_COARSE, "AX_CLOCK_MONOTONIC_COARSE vs glibc");
_Static_assert(AX_CLOCK_BOOTTIME == CLOCK_BOOTTIME, "AX_CLOCK_BOOTTIME vs glibc");
_Static_assert(AX_RUSAGE_SELF == (int)RUSAGE_SELF && AX_RUSAGE_CHILDREN == (int)RUSAGE_CHILDREN && AX_RUSAGE_THREAD == (int)RUSAGE_THREAD, "AX_RUSAGE vs glibc");
_Static_assert(AX_GRND_NONBLOCK == GRND_NONBLOCK && AX_GRND_RANDOM == GRND_RANDOM && AX_GRND_INSECURE == GRND_INSECURE, "AX_GRND vs glibc");
_Static_assert(AX_MAP_FIXED_NOREPLACE == MAP_FIXED_NOREPLACE, "AX_MAP_FIXED_NOREPLACE vs glibc");

/* madvise / mremap / msync vs glibc */
_Static_assert(AX_MADV_NORMAL == MADV_NORMAL, "AX_MADV_NORMAL vs glibc");
_Static_assert(AX_MADV_RANDOM == MADV_RANDOM, "AX_MADV_RANDOM vs glibc");
_Static_assert(AX_MADV_SEQUENTIAL == MADV_SEQUENTIAL, "AX_MADV_SEQUENTIAL vs glibc");
_Static_assert(AX_MADV_WILLNEED == MADV_WILLNEED, "AX_MADV_WILLNEED vs glibc");
_Static_assert(AX_MADV_DONTNEED == MADV_DONTNEED, "AX_MADV_DONTNEED vs glibc");
_Static_assert(AX_MADV_FREE == MADV_FREE, "AX_MADV_FREE vs glibc");
_Static_assert(AX_MADV_REMOVE == MADV_REMOVE, "AX_MADV_REMOVE vs glibc");
_Static_assert(AX_MADV_DONTFORK == MADV_DONTFORK, "AX_MADV_DONTFORK vs glibc");
_Static_assert(AX_MADV_DOFORK == MADV_DOFORK, "AX_MADV_DOFORK vs glibc");
_Static_assert(AX_MADV_MERGEABLE == MADV_MERGEABLE, "AX_MADV_MERGEABLE vs glibc");
_Static_assert(AX_MADV_UNMERGEABLE == MADV_UNMERGEABLE, "AX_MADV_UNMERGEABLE vs glibc");
_Static_assert(AX_MADV_HUGEPAGE == MADV_HUGEPAGE, "AX_MADV_HUGEPAGE vs glibc");
_Static_assert(AX_MADV_NOHUGEPAGE == MADV_NOHUGEPAGE, "AX_MADV_NOHUGEPAGE vs glibc");
_Static_assert(AX_MADV_DONTDUMP == MADV_DONTDUMP, "AX_MADV_DONTDUMP vs glibc");
_Static_assert(AX_MADV_DODUMP == MADV_DODUMP, "AX_MADV_DODUMP vs glibc");
_Static_assert(AX_MADV_WIPEONFORK == MADV_WIPEONFORK, "AX_MADV_WIPEONFORK vs glibc");
_Static_assert(AX_MADV_KEEPONFORK == MADV_KEEPONFORK, "AX_MADV_KEEPONFORK vs glibc");
_Static_assert(AX_MREMAP_MAYMOVE == MREMAP_MAYMOVE, "AX_MREMAP_MAYMOVE vs glibc");
_Static_assert(AX_MREMAP_FIXED == MREMAP_FIXED, "AX_MREMAP_FIXED vs glibc");
_Static_assert(AX_MREMAP_DONTUNMAP == MREMAP_DONTUNMAP, "AX_MREMAP_DONTUNMAP vs glibc");
_Static_assert(AX_MSYNC_ASYNC == MS_ASYNC, "AX_MSYNC_ASYNC vs glibc");
_Static_assert(AX_MSYNC_INVALIDATE == MS_INVALIDATE, "AX_MSYNC_INVALIDATE vs glibc");
_Static_assert(AX_MSYNC_SYNC == MS_SYNC, "AX_MSYNC_SYNC vs glibc");

/* FIONBIO/FIOCLEX/FIONCLEX vs glibc <sys/ioctl.h>. The TCGETS2 family is NOT compared with glibc: glibc exposes the
 * macros but leaves struct termios2 incomplete (it lives only in the kernel's asm/termbits.h, which clashes with
 * <termios.h>), so those are verified against the kernel uapi and an independent recomputation instead. */
_Static_assert(AX_FIONBIO == FIONBIO && AX_FIOCLEX == FIOCLEX && AX_FIONCLEX == FIONCLEX, "AX_FIO ioctls vs glibc");

/* *at flags and dirent d_type vs glibc <fcntl.h>/<dirent.h> */
_Static_assert(AX_AT_SYMLINK_NOFOLLOW == AT_SYMLINK_NOFOLLOW, "AX_AT_SYMLINK_NOFOLLOW vs glibc");
_Static_assert(AX_AT_SYMLINK_FOLLOW == AT_SYMLINK_FOLLOW, "AX_AT_SYMLINK_FOLLOW vs glibc");
_Static_assert(AX_AT_NO_AUTOMOUNT == AT_NO_AUTOMOUNT, "AX_AT_NO_AUTOMOUNT vs glibc");
_Static_assert(AX_AT_EMPTY_PATH == AT_EMPTY_PATH, "AX_AT_EMPTY_PATH vs glibc");
_Static_assert(AX_AT_EACCESS == AT_EACCESS, "AX_AT_EACCESS vs glibc");
_Static_assert(AX_AT_REMOVEDIR == AT_REMOVEDIR, "AX_AT_REMOVEDIR vs glibc");
_Static_assert(AX_DT_UNKNOWN == DT_UNKNOWN, "AX_DT_UNKNOWN vs glibc");
_Static_assert(AX_DT_FIFO == DT_FIFO, "AX_DT_FIFO vs glibc");
_Static_assert(AX_DT_CHR == DT_CHR, "AX_DT_CHR vs glibc");
_Static_assert(AX_DT_DIR == DT_DIR, "AX_DT_DIR vs glibc");
_Static_assert(AX_DT_BLK == DT_BLK, "AX_DT_BLK vs glibc");
_Static_assert(AX_DT_REG == DT_REG, "AX_DT_REG vs glibc");
_Static_assert(AX_DT_LNK == DT_LNK, "AX_DT_LNK vs glibc");
_Static_assert(AX_DT_SOCK == DT_SOCK, "AX_DT_SOCK vs glibc");
_Static_assert(AX_DT_WHT == DT_WHT, "AX_DT_WHT vs glibc");

/* flock, sigaltstack, rlimit vs glibc. FUTEX_* and ARCH_* have no glibc header (kernel uapi only), and MINSIGSTKSZ is a
 * runtime sysconf value in this glibc, so those are verified against the kernel uapi and the text parse only. */
_Static_assert(AX_LOCK_SH == LOCK_SH && AX_LOCK_EX == LOCK_EX && AX_LOCK_NB == LOCK_NB && AX_LOCK_UN == LOCK_UN, "AX_LOCK vs glibc");
_Static_assert(AX_SS_ONSTACK == SS_ONSTACK && AX_SS_DISABLE == SS_DISABLE, "AX_SS vs glibc");
_Static_assert(sizeof(struct ax_stack_t) == sizeof(stack_t), "ax_stack_t size vs glibc");
_Static_assert(offsetof(struct ax_stack_t, ss_flags) == offsetof(stack_t, ss_flags) && offsetof(struct ax_stack_t, ss_size) == offsetof(stack_t, ss_size), "ax_stack_t offsets vs glibc");
_Static_assert(AX_RLIMIT_CPU == (int)RLIMIT_CPU, "AX_RLIMIT_CPU vs glibc");
_Static_assert(AX_RLIMIT_FSIZE == (int)RLIMIT_FSIZE, "AX_RLIMIT_FSIZE vs glibc");
_Static_assert(AX_RLIMIT_DATA == (int)RLIMIT_DATA, "AX_RLIMIT_DATA vs glibc");
_Static_assert(AX_RLIMIT_STACK == (int)RLIMIT_STACK, "AX_RLIMIT_STACK vs glibc");
_Static_assert(AX_RLIMIT_CORE == (int)RLIMIT_CORE, "AX_RLIMIT_CORE vs glibc");
_Static_assert(AX_RLIMIT_NPROC == (int)RLIMIT_NPROC, "AX_RLIMIT_NPROC vs glibc");
_Static_assert(AX_RLIMIT_NOFILE == (int)RLIMIT_NOFILE, "AX_RLIMIT_NOFILE vs glibc");
_Static_assert(AX_RLIMIT_MEMLOCK == (int)RLIMIT_MEMLOCK, "AX_RLIMIT_MEMLOCK vs glibc");
_Static_assert(AX_RLIMIT_AS == (int)RLIMIT_AS, "AX_RLIMIT_AS vs glibc");
_Static_assert(AX_RLIMIT_LOCKS == (int)RLIMIT_LOCKS, "AX_RLIMIT_LOCKS vs glibc");
_Static_assert(AX_RLIMIT_SIGPENDING == (int)RLIMIT_SIGPENDING, "AX_RLIMIT_SIGPENDING vs glibc");
_Static_assert(AX_RLIMIT_MSGQUEUE == (int)RLIMIT_MSGQUEUE, "AX_RLIMIT_MSGQUEUE vs glibc");
_Static_assert(AX_RLIMIT_NICE == (int)RLIMIT_NICE, "AX_RLIMIT_NICE vs glibc");
_Static_assert(AX_RLIMIT_RTPRIO == (int)RLIMIT_RTPRIO, "AX_RLIMIT_RTPRIO vs glibc");
_Static_assert(AX_RLIMIT_RTTIME == (int)RLIMIT_RTTIME, "AX_RLIMIT_RTTIME vs glibc");
_Static_assert(AX_RLIMIT_RSS == (int)RLIMIT_RSS, "AX_RLIMIT_RSS vs glibc");
_Static_assert(AX_RLIM_NLIMITS == RLIM_NLIMITS, "AX_RLIM_NLIMITS vs glibc");
_Static_assert(AX_RLIM_INFINITY == (unsigned long long)RLIM_INFINITY, "AX_RLIM_INFINITY vs glibc");
_Static_assert(sizeof(struct ax_rlimit) == sizeof(struct rlimit) && offsetof(struct ax_rlimit, rlim_max) == offsetof(struct rlimit, rlim_max), "ax_rlimit vs glibc");

/* TIMER_ABSTIME, mmap flags, fcntl commands, access modes, tms vs glibc. CLONE_* are not compared (glibc needs _GNU_SOURCE
 * <sched.h> and then also matches the kernel uapi; the kernel uapi check is the one that counts). */
_Static_assert(AX_TIMER_ABSTIME == TIMER_ABSTIME, "AX_TIMER_ABSTIME vs glibc");
_Static_assert(AX_MAP_GROWSDOWN == MAP_GROWSDOWN && AX_MAP_NORESERVE == MAP_NORESERVE && AX_MAP_POPULATE == MAP_POPULATE && AX_MAP_STACK == MAP_STACK, "AX_MAP_* more flags vs glibc");
_Static_assert(AX_F_DUPFD == F_DUPFD && AX_F_GETFD == F_GETFD && AX_F_SETFD == F_SETFD && AX_F_GETFL == F_GETFL && AX_F_SETFL == F_SETFL, "AX_F_* vs glibc");
_Static_assert(AX_F_DUPFD_CLOEXEC == F_DUPFD_CLOEXEC && AX_FD_CLOEXEC == FD_CLOEXEC, "AX_F_DUPFD_CLOEXEC vs glibc");
_Static_assert(AX_F_OK == F_OK && AX_R_OK == R_OK && AX_W_OK == W_OK && AX_X_OK == X_OK, "AX_x_OK vs glibc");
_Static_assert(sizeof(struct ax_tms) == sizeof(struct tms) && offsetof(struct ax_tms, tms_cstime) == offsetof(struct tms, tms_cstime), "ax_tms vs glibc");

static int pass, fail;
static void t(const char *n, int ok) { printf("AXV-TEST %s abi_libc.%s\n", ok ? "PASS" : "FAIL", n); ok ? pass++ : fail++; }

int main(void) {
    static const unsigned long long majs[] = {0, 1, 8, 10, 136, 255, 4095, 4096, 65535, 0xfffff, 0x123456};
    static const unsigned long long mins[] = {0, 1, 7, 255, 256, 4095, 65535, 0xfffff, 0x100000, 0x12345678};
    printf("AXV-TEST BEGIN abi_libc\n");
    int ok_mk = 1, ok_ma = 1, ok_mi = 1;
    for (unsigned a = 0; a < sizeof majs / sizeof *majs; a++)
        for (unsigned b = 0; b < sizeof mins / sizeof *mins; b++) {
            dev_t h = makedev(majs[a], mins[b]);
            uint64_t m = AX_MKDEV(majs[a], mins[b]);
            if (m != (uint64_t)h) ok_mk = 0;
            if (AX_MAJOR(h) != major(h)) ok_ma = 0;
            if (AX_MINOR(h) != minor(h)) ok_mi = 0;
        }
    t("mkdev_matches_glibc_makedev", ok_mk);
    t("major_matches_glibc", ok_ma);
    t("minor_matches_glibc", ok_mi);
    t("mkdev_roundtrip_small", AX_MAJOR(AX_MKDEV(8, 1)) == 8 && AX_MINOR(AX_MKDEV(8, 1)) == 1);
    t("enotsup_alias", AX_ENOTSUP == ENOTSUP && AX_ENOTSUP == 95 && AX_ENOTSUP == AX_EOPNOTSUPP);
    t("edeadlk_enolck_euclean", AX_EDEADLK == EDEADLK && AX_ENOLCK == ENOLCK && AX_EUCLEAN == EUCLEAN);
    {   /* wait status macros vs glibc over every 16-bit status, plus the named samples (clean exit, SIGABRT, SIGABRT+core, stopped) */
        int ok = 1;
        static const int samples[] = {0x0000, 0x0006, 0x0086, 0x137f, 0x0100, 0x7f00, 0x0009};
        for (unsigned i = 0; i < sizeof samples / sizeof *samples; i++) {
            int w = samples[i];
            if (AX_WIFEXITED(w) != !!WIFEXITED(w) || AX_WIFSIGNALED(w) != !!WIFSIGNALED(w) || AX_WIFSTOPPED(w) != !!WIFSTOPPED(w)) ok = 0;
        }
        for (int w = 0; w <= 0xffff; w++) {
            if (!AX_WIFEXITED(w) != !WIFEXITED(w) || !AX_WIFSIGNALED(w) != !WIFSIGNALED(w) || !AX_WIFSTOPPED(w) != !WIFSTOPPED(w)) ok = 0;
            if (!AX_WCOREDUMP(w) != !WCOREDUMP(w)) ok = 0;
            if (WIFEXITED(w) && AX_WEXITSTATUS(w) != WEXITSTATUS(w)) ok = 0;
            if (WIFSIGNALED(w) && AX_WTERMSIG(w) != WTERMSIG(w)) ok = 0;
            if (WIFSTOPPED(w) && AX_WSTOPSIG(w) != WSTOPSIG(w)) ok = 0;
        }
        ok = ok && AX_WTERMSIG(0x0086) == 6 && AX_WCOREDUMP(0x0086) && !AX_WCOREDUMP(0x0006) && AX_WSTOPSIG(0x137f) == 0x13 && AX_WEXITSTATUS(0x0100) == 1;
        t("wait_macros_match_glibc", ok);
    }
    printf("AXV-TEST END abi_libc pass=%d fail=%d skip=0\n", pass, fail);
    return fail ? 1 : 0;
}
