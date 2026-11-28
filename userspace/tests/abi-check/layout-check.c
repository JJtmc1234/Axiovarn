/* SPDX-License-Identifier: MIT */
/* Compares ax/abi_types.h to the host's Linux uapi headers. Compile failure = mismatch.
 * Only kernel uapi headers are included (not libc <signal.h>/<sys/stat.h>) to avoid clashes. */
#include <stddef.h>
#include <linux/types.h>
#include <linux/time_types.h>
#include <linux/uio.h>
#include <linux/utsname.h>
#include <linux/auxvec.h>
#include <linux/fcntl.h>
#include <linux/mman.h>
#include <linux/wait.h>
#include <linux/reboot.h>
#include <linux/stat.h>
#include <linux/mount.h>
#include <linux/msdos_fs.h>
#include <linux/fs.h>
#include <linux/time.h>
#include <linux/resource.h>
#include <linux/futex.h>
#include <linux/sched.h>
#include <linux/times.h>
#include <asm/mman.h>
#include <asm/prctl.h>
#include <linux/signal.h>
#include <linux/random.h>
#include <linux/posix_types.h>
#include <asm/poll.h>
#include <asm/statfs.h>
#include <asm/stat.h>
#include <asm/termbits.h>
#include <asm/termios.h>
#include <asm/ioctls.h>
#include <asm/signal.h>
#include <asm/siginfo.h>
#include <ax/abi_types.h>

#define SZ(a, b)        _Static_assert(sizeof(a) == sizeof(b), "sizeof " #a)
#define OFF(A, B, f, g) _Static_assert(offsetof(A, f) == offsetof(B, g), "offsetof " #A "." #f); \
    _Static_assert(sizeof(((A *)0)->f) == sizeof(((B *)0)->g), "sizeof member " #A "." #f)
#define VAL(a, b)       _Static_assert((a) == (b), #a)

SZ(struct ax_timespec, struct __kernel_timespec);
OFF(struct ax_timespec, struct __kernel_timespec, tv_sec, tv_sec);
OFF(struct ax_timespec, struct __kernel_timespec, tv_nsec, tv_nsec);
SZ(struct ax_timeval, struct __kernel_old_timeval);
OFF(struct ax_timeval, struct __kernel_old_timeval, tv_usec, tv_usec);
SZ(struct ax_iovec, struct iovec);
OFF(struct ax_iovec, struct iovec, iov_base, iov_base);
OFF(struct ax_iovec, struct iovec, iov_len, iov_len);

SZ(struct ax_stat, struct stat);
OFF(struct ax_stat, struct stat, st_dev, st_dev);
OFF(struct ax_stat, struct stat, st_ino, st_ino);
OFF(struct ax_stat, struct stat, st_nlink, st_nlink);
OFF(struct ax_stat, struct stat, st_mode, st_mode);
OFF(struct ax_stat, struct stat, st_uid, st_uid);
OFF(struct ax_stat, struct stat, st_gid, st_gid);
OFF(struct ax_stat, struct stat, st_rdev, st_rdev);
OFF(struct ax_stat, struct stat, st_size, st_size);
OFF(struct ax_stat, struct stat, st_blksize, st_blksize);
OFF(struct ax_stat, struct stat, st_blocks, st_blocks);
OFF(struct ax_stat, struct stat, st_atime_sec, st_atime);
OFF(struct ax_stat, struct stat, st_atime_nsec, st_atime_nsec);
OFF(struct ax_stat, struct stat, st_mtime_sec, st_mtime);
OFF(struct ax_stat, struct stat, st_ctime_nsec, st_ctime_nsec);

SZ(struct ax_utsname, struct new_utsname);
OFF(struct ax_utsname, struct new_utsname, sysname, sysname);
OFF(struct ax_utsname, struct new_utsname, release, release);
OFF(struct ax_utsname, struct new_utsname, machine, machine);
OFF(struct ax_utsname, struct new_utsname, domainname, domainname);

SZ(struct ax_termios, struct termios);
OFF(struct ax_termios, struct termios, c_lflag, c_lflag);
OFF(struct ax_termios, struct termios, c_line, c_line);
OFF(struct ax_termios, struct termios, c_cc, c_cc);
VAL(AX_NCCS, NCCS);
SZ(struct ax_winsize, struct winsize);
OFF(struct ax_winsize, struct winsize, ws_ypixel, ws_ypixel);
VAL(AX_TCGETS, TCGETS); VAL(AX_TCSETS, TCSETS); VAL(AX_TCSETSW, TCSETSW); VAL(AX_TCSETSF, TCSETSF);
VAL(AX_TIOCGWINSZ, TIOCGWINSZ); VAL(AX_TIOCSWINSZ, TIOCSWINSZ);

SZ(struct ax_sigaction, struct sigaction);
OFF(struct ax_sigaction, struct sigaction, handler, sa_handler);
OFF(struct ax_sigaction, struct sigaction, flags, sa_flags);
OFF(struct ax_sigaction, struct sigaction, restorer, sa_restorer);
OFF(struct ax_sigaction, struct sigaction, mask, sa_mask);
SZ(ax_sigset_t, sigset_t); /* AX_NSIG=64 not checkable: uapi NSIG is the legacy 32, kernel _NSIG is not exported */
SZ(struct ax_siginfo, siginfo_t);
OFF(struct ax_siginfo, siginfo_t, si_signo, si_signo);
OFF(struct ax_siginfo, siginfo_t, si_errno, si_errno);
OFF(struct ax_siginfo, siginfo_t, si_code, si_code);


VAL(AX_AT_NULL, AT_NULL); VAL(AX_AT_IGNORE, AT_IGNORE); VAL(AX_AT_EXECFD, AT_EXECFD);
VAL(AX_AT_PHDR, AT_PHDR); VAL(AX_AT_PHENT, AT_PHENT); VAL(AX_AT_PHNUM, AT_PHNUM);
VAL(AX_AT_PAGESZ, AT_PAGESZ); VAL(AX_AT_BASE, AT_BASE); VAL(AX_AT_FLAGS, AT_FLAGS);
VAL(AX_AT_ENTRY, AT_ENTRY); VAL(AX_AT_NOTELF, AT_NOTELF); VAL(AX_AT_UID, AT_UID);
VAL(AX_AT_EUID, AT_EUID); VAL(AX_AT_GID, AT_GID); VAL(AX_AT_EGID, AT_EGID);
VAL(AX_AT_PLATFORM, AT_PLATFORM); VAL(AX_AT_HWCAP, AT_HWCAP); VAL(AX_AT_CLKTCK, AT_CLKTCK);
VAL(AX_AT_SECURE, AT_SECURE); VAL(AX_AT_RANDOM, AT_RANDOM); VAL(AX_AT_EXECFN, AT_EXECFN);

VAL(AX_O_RDONLY, O_RDONLY); VAL(AX_O_WRONLY, O_WRONLY); VAL(AX_O_RDWR, O_RDWR);
VAL(AX_O_CREAT, O_CREAT); VAL(AX_O_EXCL, O_EXCL); VAL(AX_O_TRUNC, O_TRUNC);
VAL(AX_O_APPEND, O_APPEND); VAL(AX_O_NONBLOCK, O_NONBLOCK); VAL(AX_O_DIRECTORY, O_DIRECTORY);
VAL(AX_O_CLOEXEC, O_CLOEXEC); VAL(AX_AT_FDCWD, AT_FDCWD);
VAL(AX_O_ACCMODE, O_ACCMODE);
VAL(AX_O_NOCTTY, O_NOCTTY);
VAL(AX_O_DSYNC, O_DSYNC);
VAL(AX_O_DIRECT, O_DIRECT);
VAL(AX_O_NOFOLLOW, O_NOFOLLOW);
VAL(AX_O_NOATIME, O_NOATIME);
VAL(AX_O_SYNC, O_SYNC);
VAL(AX_O_PATH, O_PATH);
VAL(AX_O_TMPFILE, O_TMPFILE);
VAL(AX_TIOCSCTTY, TIOCSCTTY);
VAL(AX_TIOCGPGRP, TIOCGPGRP);
VAL(AX_TIOCSPGRP, TIOCSPGRP);
VAL(AX_FIONREAD, FIONREAD);
VAL(AX_TIOCNOTTY, TIOCNOTTY);
VAL(AX_TIOCGSID, TIOCGSID);
VAL(AX_IGNBRK, IGNBRK);
VAL(AX_BRKINT, BRKINT);
VAL(AX_IGNPAR, IGNPAR);
VAL(AX_PARMRK, PARMRK);
VAL(AX_INPCK, INPCK);
VAL(AX_ISTRIP, ISTRIP);
VAL(AX_INLCR, INLCR);
VAL(AX_IGNCR, IGNCR);
VAL(AX_ICRNL, ICRNL);
VAL(AX_IUCLC, IUCLC);
VAL(AX_IXON, IXON);
VAL(AX_IXANY, IXANY);
VAL(AX_IXOFF, IXOFF);
VAL(AX_IMAXBEL, IMAXBEL);
VAL(AX_IUTF8, IUTF8);
VAL(AX_OPOST, OPOST);
VAL(AX_OLCUC, OLCUC);
VAL(AX_ONLCR, ONLCR);
VAL(AX_OCRNL, OCRNL);
VAL(AX_ONOCR, ONOCR);
VAL(AX_ONLRET, ONLRET);
VAL(AX_OFILL, OFILL);
VAL(AX_OFDEL, OFDEL);
VAL(AX_CSIZE, CSIZE);
VAL(AX_CS5, CS5);
VAL(AX_CS6, CS6);
VAL(AX_CS7, CS7);
VAL(AX_CS8, CS8);
VAL(AX_CSTOPB, CSTOPB);
VAL(AX_CREAD, CREAD);
VAL(AX_PARENB, PARENB);
VAL(AX_PARODD, PARODD);
VAL(AX_HUPCL, HUPCL);
VAL(AX_CLOCAL, CLOCAL);
VAL(AX_CBAUD, CBAUD);
VAL(AX_B0, B0);
VAL(AX_B9600, B9600);
VAL(AX_B19200, B19200);
VAL(AX_B38400, B38400);
VAL(AX_B57600, B57600);
VAL(AX_B115200, B115200);
VAL(AX_ISIG, ISIG);
VAL(AX_ICANON, ICANON);
VAL(AX_XCASE, XCASE);
VAL(AX_ECHO, ECHO);
VAL(AX_ECHOE, ECHOE);
VAL(AX_ECHOK, ECHOK);
VAL(AX_ECHONL, ECHONL);
VAL(AX_NOFLSH, NOFLSH);
VAL(AX_TOSTOP, TOSTOP);
VAL(AX_ECHOCTL, ECHOCTL);
VAL(AX_ECHOPRT, ECHOPRT);
VAL(AX_ECHOKE, ECHOKE);
VAL(AX_FLUSHO, FLUSHO);
VAL(AX_PENDIN, PENDIN);
VAL(AX_IEXTEN, IEXTEN);
VAL(AX_EXTPROC, EXTPROC);
VAL(AX_VINTR, VINTR);
VAL(AX_VQUIT, VQUIT);
VAL(AX_VERASE, VERASE);
VAL(AX_VKILL, VKILL);
VAL(AX_VEOF, VEOF);
VAL(AX_VTIME, VTIME);
VAL(AX_VMIN, VMIN);
VAL(AX_VSWTC, VSWTC);
VAL(AX_VSTART, VSTART);
VAL(AX_VSTOP, VSTOP);
VAL(AX_VSUSP, VSUSP);
VAL(AX_VEOL, VEOL);
VAL(AX_VREPRINT, VREPRINT);
VAL(AX_VDISCARD, VDISCARD);
VAL(AX_VWERASE, VWERASE);
VAL(AX_VLNEXT, VLNEXT);
VAL(AX_VEOL2, VEOL2);
VAL(AX_SIGHUP, SIGHUP);
VAL(AX_SIGINT, SIGINT);
VAL(AX_SIGQUIT, SIGQUIT);
VAL(AX_SIGILL, SIGILL);
VAL(AX_SIGTRAP, SIGTRAP);
VAL(AX_SIGABRT, SIGABRT);
VAL(AX_SIGBUS, SIGBUS);
VAL(AX_SIGFPE, SIGFPE);
VAL(AX_SIGKILL, SIGKILL);
VAL(AX_SIGUSR1, SIGUSR1);
VAL(AX_SIGSEGV, SIGSEGV);
VAL(AX_SIGUSR2, SIGUSR2);
VAL(AX_SIGPIPE, SIGPIPE);
VAL(AX_SIGALRM, SIGALRM);
VAL(AX_SIGTERM, SIGTERM);
VAL(AX_SIGSTKFLT, SIGSTKFLT);
VAL(AX_SIGCHLD, SIGCHLD);
VAL(AX_SIGCONT, SIGCONT);
VAL(AX_SIGSTOP, SIGSTOP);
VAL(AX_SIGTSTP, SIGTSTP);
VAL(AX_SIGTTIN, SIGTTIN);
VAL(AX_SIGTTOU, SIGTTOU);
VAL(AX_SIGURG, SIGURG);
VAL(AX_SIGXCPU, SIGXCPU);
VAL(AX_SIGXFSZ, SIGXFSZ);
VAL(AX_SIGVTALRM, SIGVTALRM);
VAL(AX_SIGPROF, SIGPROF);
VAL(AX_SIGWINCH, SIGWINCH);
VAL(AX_SIGIO, SIGIO);
VAL(AX_SIGPWR, SIGPWR);
VAL(AX_SIGSYS, SIGSYS);
VAL(AX_SIGRTMIN, SIGRTMIN);
VAL(AX_SA_NOCLDSTOP, SA_NOCLDSTOP);
VAL(AX_SA_NOCLDWAIT, SA_NOCLDWAIT);
VAL(AX_SA_SIGINFO, SA_SIGINFO);
VAL(AX_SA_RESTORER, SA_RESTORER);
VAL(AX_SA_ONSTACK, SA_ONSTACK);
VAL(AX_SA_RESTART, SA_RESTART);
VAL(AX_SA_NODEFER, SA_NODEFER);
VAL(AX_SA_RESETHAND, SA_RESETHAND);
VAL(AX_SIG_BLOCK, SIG_BLOCK);
VAL(AX_SIG_UNBLOCK, SIG_UNBLOCK);
VAL(AX_SIG_SETMASK, SIG_SETMASK);
VAL(AX_SIG_DFL, (unsigned long)SIG_DFL); VAL(AX_SIG_IGN, (unsigned long)SIG_IGN); VAL(AX_SIG_ERR, (unsigned long)SIG_ERR);
_Static_assert(AX_SIGRTMAX == AX_NSIG, "rt signal range");
VAL(AX_PROT_NONE, PROT_NONE); VAL(AX_PROT_READ, PROT_READ); VAL(AX_PROT_WRITE, PROT_WRITE);
VAL(AX_PROT_EXEC, PROT_EXEC); VAL(AX_MAP_SHARED, MAP_SHARED); VAL(AX_MAP_PRIVATE, MAP_PRIVATE);
VAL(AX_MAP_FIXED, MAP_FIXED); VAL(AX_MAP_ANONYMOUS, MAP_ANONYMOUS);
VAL(AX_WNOHANG, WNOHANG); VAL(AX_WUNTRACED, WUNTRACED);

VAL(AX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC1);
VAL(AX_REBOOT_MAGIC2, LINUX_REBOOT_MAGIC2);
VAL(AX_REBOOT_MAGIC2A, LINUX_REBOOT_MAGIC2A);
VAL(AX_REBOOT_MAGIC2B, LINUX_REBOOT_MAGIC2B);
VAL(AX_REBOOT_MAGIC2C, LINUX_REBOOT_MAGIC2C);
VAL(AX_REBOOT_CMD_RESTART, LINUX_REBOOT_CMD_RESTART);
VAL(AX_REBOOT_CMD_HALT, LINUX_REBOOT_CMD_HALT);
VAL(AX_REBOOT_CMD_CAD_ON, LINUX_REBOOT_CMD_CAD_ON);
VAL(AX_REBOOT_CMD_CAD_OFF, LINUX_REBOOT_CMD_CAD_OFF);
VAL(AX_REBOOT_CMD_POWER_OFF, LINUX_REBOOT_CMD_POWER_OFF);
VAL(AX_REBOOT_CMD_RESTART2, LINUX_REBOOT_CMD_RESTART2);
VAL(AX_REBOOT_CMD_SW_SUSPEND, LINUX_REBOOT_CMD_SW_SUSPEND);
VAL(AX_REBOOT_CMD_KEXEC, LINUX_REBOOT_CMD_KEXEC);

VAL(AX_S_IFMT, S_IFMT);
VAL(AX_S_IFSOCK, S_IFSOCK);
VAL(AX_S_IFLNK, S_IFLNK);
VAL(AX_S_IFREG, S_IFREG);
VAL(AX_S_IFBLK, S_IFBLK);
VAL(AX_S_IFDIR, S_IFDIR);
VAL(AX_S_IFCHR, S_IFCHR);
VAL(AX_S_IFIFO, S_IFIFO);
VAL(AX_S_ISUID, S_ISUID);
VAL(AX_S_ISGID, S_ISGID);
VAL(AX_S_ISVTX, S_ISVTX);
VAL(AX_S_IRWXU, S_IRWXU);
VAL(AX_S_IRUSR, S_IRUSR);
VAL(AX_S_IWUSR, S_IWUSR);
VAL(AX_S_IXUSR, S_IXUSR);
VAL(AX_S_IRWXG, S_IRWXG);
VAL(AX_S_IRGRP, S_IRGRP);
VAL(AX_S_IWGRP, S_IWGRP);
VAL(AX_S_IXGRP, S_IXGRP);
VAL(AX_S_IRWXO, S_IRWXO);
VAL(AX_S_IROTH, S_IROTH);
VAL(AX_S_IWOTH, S_IWOTH);
VAL(AX_S_IXOTH, S_IXOTH);

VAL(AX_MS_RDONLY, MS_RDONLY);
VAL(AX_MS_NOSUID, MS_NOSUID);
VAL(AX_MS_NODEV, MS_NODEV);
VAL(AX_MS_NOEXEC, MS_NOEXEC);
VAL(AX_MS_SYNCHRONOUS, MS_SYNCHRONOUS);
VAL(AX_MS_REMOUNT, MS_REMOUNT);
VAL(AX_MS_MANDLOCK, MS_MANDLOCK);
VAL(AX_MS_DIRSYNC, MS_DIRSYNC);
VAL(AX_MS_NOSYMFOLLOW, MS_NOSYMFOLLOW);
VAL(AX_MS_NOATIME, MS_NOATIME);
VAL(AX_MS_NODIRATIME, MS_NODIRATIME);
VAL(AX_MS_BIND, MS_BIND);
VAL(AX_MS_MOVE, MS_MOVE);
VAL(AX_MS_REC, MS_REC);
VAL(AX_MS_SILENT, MS_SILENT);
VAL(AX_MS_RELATIME, MS_RELATIME);
VAL(AX_MS_STRICTATIME, MS_STRICTATIME);
SZ(struct ax_statfs, struct statfs);
OFF(struct ax_statfs, struct statfs, f_type, f_type);
OFF(struct ax_statfs, struct statfs, f_bsize, f_bsize);
OFF(struct ax_statfs, struct statfs, f_blocks, f_blocks);
OFF(struct ax_statfs, struct statfs, f_bfree, f_bfree);
OFF(struct ax_statfs, struct statfs, f_bavail, f_bavail);
OFF(struct ax_statfs, struct statfs, f_files, f_files);
OFF(struct ax_statfs, struct statfs, f_ffree, f_ffree);
OFF(struct ax_statfs, struct statfs, f_fsid, f_fsid);
OFF(struct ax_statfs, struct statfs, f_namelen, f_namelen);
OFF(struct ax_statfs, struct statfs, f_frsize, f_frsize);
OFF(struct ax_statfs, struct statfs, f_flags, f_flags);
OFF(struct ax_statfs, struct statfs, f_spare, f_spare);
_Static_assert(sizeof(struct ax_statfs) == 120, "ax_statfs is 120 bytes");

VAL(AX_FAT_IOCTL_GET_ATTRIBUTES, FAT_IOCTL_GET_ATTRIBUTES); VAL(AX_FAT_IOCTL_SET_ATTRIBUTES, FAT_IOCTL_SET_ATTRIBUTES);
VAL(AX_FAT_ATTR_RO, ATTR_RO); VAL(AX_FAT_ATTR_HIDDEN, ATTR_HIDDEN); VAL(AX_FAT_ATTR_SYS, ATTR_SYS);
VAL(AX_FAT_ATTR_VOLUME, ATTR_VOLUME); VAL(AX_FAT_ATTR_DIR, ATTR_DIR); VAL(AX_FAT_ATTR_ARCH, ATTR_ARCH);
VAL(AX_FS_IOC_GETFLAGS, FS_IOC_GETFLAGS); VAL(AX_FS_IOC_SETFLAGS, FS_IOC_SETFLAGS);
/* the argument size encoded in the request must match the type the handler copies */
_Static_assert(_IOC_SIZE(AX_FAT_IOCTL_GET_ATTRIBUTES) == sizeof(uint32_t), "FAT attr arg is u32");
_Static_assert(_IOC_SIZE(AX_FS_IOC_GETFLAGS) == sizeof(long), "FS flags arg is long");


SZ(struct ax_pollfd, struct pollfd);
OFF(struct ax_pollfd, struct pollfd, fd, fd); OFF(struct ax_pollfd, struct pollfd, events, events); OFF(struct ax_pollfd, struct pollfd, revents, revents);
_Static_assert(sizeof(struct ax_pollfd) == 8, "pollfd is 8 bytes");
SZ(ax_fd_set, __kernel_fd_set);
_Static_assert(sizeof(ax_fd_set) == 128 && AX_FD_SETSIZE == __FD_SETSIZE, "fd_set 128 bytes / 1024 bits");
SZ(struct ax_rusage, struct rusage);
_Static_assert(sizeof(struct ax_rusage) == 144, "rusage is 144 bytes");
OFF(struct ax_rusage, struct rusage, ru_utime, ru_utime); OFF(struct ax_rusage, struct rusage, ru_stime, ru_stime);
OFF(struct ax_rusage, struct rusage, ru_maxrss, ru_maxrss); OFF(struct ax_rusage, struct rusage, ru_ixrss, ru_ixrss);
OFF(struct ax_rusage, struct rusage, ru_idrss, ru_idrss); OFF(struct ax_rusage, struct rusage, ru_isrss, ru_isrss);
OFF(struct ax_rusage, struct rusage, ru_minflt, ru_minflt); OFF(struct ax_rusage, struct rusage, ru_majflt, ru_majflt);
OFF(struct ax_rusage, struct rusage, ru_nswap, ru_nswap); OFF(struct ax_rusage, struct rusage, ru_inblock, ru_inblock);
OFF(struct ax_rusage, struct rusage, ru_oublock, ru_oublock); OFF(struct ax_rusage, struct rusage, ru_msgsnd, ru_msgsnd);
OFF(struct ax_rusage, struct rusage, ru_msgrcv, ru_msgrcv); OFF(struct ax_rusage, struct rusage, ru_nsignals, ru_nsignals);
OFF(struct ax_rusage, struct rusage, ru_nvcsw, ru_nvcsw); OFF(struct ax_rusage, struct rusage, ru_nivcsw, ru_nivcsw);
SZ(struct ax_timezone, struct timezone);
OFF(struct ax_timezone, struct timezone, tz_minuteswest, tz_minuteswest); OFF(struct ax_timezone, struct timezone, tz_dsttime, tz_dsttime);
VAL(AX_POLLIN, POLLIN);
VAL(AX_POLLPRI, POLLPRI);
VAL(AX_POLLOUT, POLLOUT);
VAL(AX_POLLERR, POLLERR);
VAL(AX_POLLHUP, POLLHUP);
VAL(AX_POLLNVAL, POLLNVAL);
VAL(AX_POLLRDNORM, POLLRDNORM);
VAL(AX_POLLRDBAND, POLLRDBAND);
VAL(AX_POLLWRNORM, POLLWRNORM);
VAL(AX_POLLWRBAND, POLLWRBAND);
VAL(AX_POLLRDHUP, POLLRDHUP);
VAL(AX_CLOCK_REALTIME, CLOCK_REALTIME);
VAL(AX_CLOCK_MONOTONIC, CLOCK_MONOTONIC);
VAL(AX_CLOCK_PROCESS_CPUTIME_ID, CLOCK_PROCESS_CPUTIME_ID);
VAL(AX_CLOCK_THREAD_CPUTIME_ID, CLOCK_THREAD_CPUTIME_ID);
VAL(AX_CLOCK_MONOTONIC_RAW, CLOCK_MONOTONIC_RAW);
VAL(AX_CLOCK_REALTIME_COARSE, CLOCK_REALTIME_COARSE);
VAL(AX_CLOCK_MONOTONIC_COARSE, CLOCK_MONOTONIC_COARSE);
VAL(AX_CLOCK_BOOTTIME, CLOCK_BOOTTIME);
VAL(AX_RUSAGE_SELF, RUSAGE_SELF); VAL(AX_RUSAGE_CHILDREN, RUSAGE_CHILDREN); VAL(AX_RUSAGE_THREAD, RUSAGE_THREAD);
VAL(AX_GRND_NONBLOCK, GRND_NONBLOCK); VAL(AX_GRND_RANDOM, GRND_RANDOM); VAL(AX_GRND_INSECURE, GRND_INSECURE);
VAL(AX_MAP_FIXED_NOREPLACE, MAP_FIXED_NOREPLACE);

VAL(AX_MADV_NORMAL, MADV_NORMAL);
VAL(AX_MADV_RANDOM, MADV_RANDOM);
VAL(AX_MADV_SEQUENTIAL, MADV_SEQUENTIAL);
VAL(AX_MADV_WILLNEED, MADV_WILLNEED);
VAL(AX_MADV_DONTNEED, MADV_DONTNEED);
VAL(AX_MADV_FREE, MADV_FREE);
VAL(AX_MADV_REMOVE, MADV_REMOVE);
VAL(AX_MADV_DONTFORK, MADV_DONTFORK);
VAL(AX_MADV_DOFORK, MADV_DOFORK);
VAL(AX_MADV_MERGEABLE, MADV_MERGEABLE);
VAL(AX_MADV_UNMERGEABLE, MADV_UNMERGEABLE);
VAL(AX_MADV_HUGEPAGE, MADV_HUGEPAGE);
VAL(AX_MADV_NOHUGEPAGE, MADV_NOHUGEPAGE);
VAL(AX_MADV_DONTDUMP, MADV_DONTDUMP);
VAL(AX_MADV_DODUMP, MADV_DODUMP);
VAL(AX_MADV_WIPEONFORK, MADV_WIPEONFORK);
VAL(AX_MADV_KEEPONFORK, MADV_KEEPONFORK);
VAL(AX_MREMAP_MAYMOVE, MREMAP_MAYMOVE);
VAL(AX_MREMAP_FIXED, MREMAP_FIXED);
VAL(AX_MREMAP_DONTUNMAP, MREMAP_DONTUNMAP);
VAL(AX_MSYNC_ASYNC, MS_ASYNC);
VAL(AX_MSYNC_INVALIDATE, MS_INVALIDATE);
VAL(AX_MSYNC_SYNC, MS_SYNC);
/* naming trap: the msync flags must not exist under the mount-flag prefix */
#if defined(AX_MS_ASYNC) || defined(AX_MS_INVALIDATE) || defined(AX_MS_SYNC)
_Static_assert(0, "AX_MS_ASYNC/INVALIDATE/SYNC must not exist: msync flags are AX_MSYNC_*");
#endif
_Static_assert(AX_MSYNC_SYNC != AX_MS_SYNCHRONOUS && AX_MSYNC_INVALIDATE != AX_MS_RDONLY, "msync and mount flags are different sets");

VAL(AX_FIONBIO, FIONBIO); VAL(AX_FIONCLEX, FIONCLEX); VAL(AX_FIOCLEX, FIOCLEX);
SZ(struct ax_termios2, struct termios2);
_Static_assert(sizeof(struct ax_termios2) == 44, "termios2 is 44 bytes");
OFF(struct ax_termios2, struct termios2, c_iflag, c_iflag); OFF(struct ax_termios2, struct termios2, c_oflag, c_oflag);
OFF(struct ax_termios2, struct termios2, c_cflag, c_cflag); OFF(struct ax_termios2, struct termios2, c_lflag, c_lflag);
OFF(struct ax_termios2, struct termios2, c_line, c_line); OFF(struct ax_termios2, struct termios2, c_cc, c_cc);
OFF(struct ax_termios2, struct termios2, c_ispeed, c_ispeed); OFF(struct ax_termios2, struct termios2, c_ospeed, c_ospeed);
VAL(AX_TCGETS2, TCGETS2); VAL(AX_TCSETS2, TCSETS2); VAL(AX_TCSETSW2, TCSETSW2); VAL(AX_TCSETSF2, TCSETSF2);
_Static_assert(_IOC_SIZE(AX_TCGETS2) == sizeof(struct ax_termios2), "TCGETS2 encodes the termios2 size");

VAL(AX_AT_SYMLINK_NOFOLLOW, AT_SYMLINK_NOFOLLOW);
VAL(AX_AT_SYMLINK_FOLLOW, AT_SYMLINK_FOLLOW);
VAL(AX_AT_NO_AUTOMOUNT, AT_NO_AUTOMOUNT);
VAL(AX_AT_EMPTY_PATH, AT_EMPTY_PATH);
VAL(AX_AT_EACCESS, AT_EACCESS);
VAL(AX_AT_REMOVEDIR, AT_REMOVEDIR);

VAL(AX_FUTEX_WAIT, FUTEX_WAIT); VAL(AX_FUTEX_WAKE, FUTEX_WAKE);
VAL(AX_FUTEX_PRIVATE_FLAG, FUTEX_PRIVATE_FLAG); VAL(AX_FUTEX_CLOCK_REALTIME, FUTEX_CLOCK_REALTIME);
VAL(AX_ARCH_SET_GS, ARCH_SET_GS); VAL(AX_ARCH_SET_FS, ARCH_SET_FS); VAL(AX_ARCH_GET_FS, ARCH_GET_FS); VAL(AX_ARCH_GET_GS, ARCH_GET_GS);
VAL(AX_LOCK_SH, LOCK_SH); VAL(AX_LOCK_EX, LOCK_EX); VAL(AX_LOCK_NB, LOCK_NB); VAL(AX_LOCK_UN, LOCK_UN);
VAL(AX_SS_ONSTACK, SS_ONSTACK); VAL(AX_SS_DISABLE, SS_DISABLE); VAL(AX_MINSIGSTKSZ, MINSIGSTKSZ);
SZ(struct ax_stack_t, stack_t);
_Static_assert(sizeof(struct ax_stack_t) == 24, "stack_t is 24 bytes");
OFF(struct ax_stack_t, stack_t, ss_sp, ss_sp); OFF(struct ax_stack_t, stack_t, ss_flags, ss_flags); OFF(struct ax_stack_t, stack_t, ss_size, ss_size);
VAL(AX_RLIMIT_CPU, RLIMIT_CPU);
VAL(AX_RLIMIT_FSIZE, RLIMIT_FSIZE);
VAL(AX_RLIMIT_DATA, RLIMIT_DATA);
VAL(AX_RLIMIT_STACK, RLIMIT_STACK);
VAL(AX_RLIMIT_CORE, RLIMIT_CORE);
VAL(AX_RLIMIT_RSS, RLIMIT_RSS);
VAL(AX_RLIMIT_NPROC, RLIMIT_NPROC);
VAL(AX_RLIMIT_NOFILE, RLIMIT_NOFILE);
VAL(AX_RLIMIT_MEMLOCK, RLIMIT_MEMLOCK);
VAL(AX_RLIMIT_AS, RLIMIT_AS);
VAL(AX_RLIMIT_LOCKS, RLIMIT_LOCKS);
VAL(AX_RLIMIT_SIGPENDING, RLIMIT_SIGPENDING);
VAL(AX_RLIMIT_MSGQUEUE, RLIMIT_MSGQUEUE);
VAL(AX_RLIMIT_NICE, RLIMIT_NICE);
VAL(AX_RLIMIT_RTPRIO, RLIMIT_RTPRIO);
VAL(AX_RLIMIT_RTTIME, RLIMIT_RTTIME);
VAL(AX_RLIM_NLIMITS, RLIM_NLIMITS);
_Static_assert(AX_RLIM_INFINITY == (unsigned long long)RLIM_INFINITY, "AX_RLIM_INFINITY");
SZ(struct ax_rlimit, struct rlimit);
_Static_assert(sizeof(struct ax_rlimit) == 16, "rlimit is 16 bytes");
OFF(struct ax_rlimit, struct rlimit, rlim_cur, rlim_cur); OFF(struct ax_rlimit, struct rlimit, rlim_max, rlim_max);

VAL(AX_TIMER_ABSTIME, TIMER_ABSTIME);
VAL(AX_MAP_GROWSDOWN, MAP_GROWSDOWN); VAL(AX_MAP_NORESERVE, MAP_NORESERVE); VAL(AX_MAP_POPULATE, MAP_POPULATE); VAL(AX_MAP_STACK, MAP_STACK);
VAL(AX_F_DUPFD, F_DUPFD); VAL(AX_F_GETFD, F_GETFD); VAL(AX_F_SETFD, F_SETFD); VAL(AX_F_GETFL, F_GETFL); VAL(AX_F_SETFL, F_SETFL);
VAL(AX_F_DUPFD_CLOEXEC, F_DUPFD_CLOEXEC); VAL(AX_FD_CLOEXEC, FD_CLOEXEC);
VAL(AX_CLONE_VM, CLONE_VM); VAL(AX_CLONE_FS, CLONE_FS); VAL(AX_CLONE_FILES, CLONE_FILES); VAL(AX_CLONE_SIGHAND, CLONE_SIGHAND);
VAL(AX_CLONE_THREAD, CLONE_THREAD); VAL(AX_CLONE_SETTLS, CLONE_SETTLS); VAL(AX_CLONE_PARENT_SETTID, CLONE_PARENT_SETTID);
VAL(AX_CLONE_CHILD_CLEARTID, CLONE_CHILD_CLEARTID); VAL(AX_CLONE_CHILD_SETTID, CLONE_CHILD_SETTID);
SZ(struct ax_tms, struct tms); _Static_assert(sizeof(struct ax_tms) == 32, "tms is 32 bytes");
OFF(struct ax_tms, struct tms, tms_utime, tms_utime); OFF(struct ax_tms, struct tms, tms_stime, tms_stime);
OFF(struct ax_tms, struct tms, tms_cutime, tms_cutime); OFF(struct ax_tms, struct tms, tms_cstime, tms_cstime);

/* DRAFT ax_procinfo: no Linux counterpart, so fixed expected values. */
_Static_assert(sizeof(struct ax_procinfo) == 80, "ax_procinfo size");
_Static_assert(offsetof(struct ax_procinfo, pid) == 4 && offsetof(struct ax_procinfo, state) == 20 &&
               offsetof(struct ax_procinfo, nthreads) == 24 && offsetof(struct ax_procinfo, start_ns) == 32 &&
               offsetof(struct ax_procinfo, rss_bytes) == 56 && offsetof(struct ax_procinfo, comm) == 64,
               "ax_procinfo offsets");
#define PI4(f) _Static_assert(sizeof(((struct ax_procinfo *)0)->f) == 4, "ax_procinfo." #f " must be 4 bytes")
#define PI8(f) _Static_assert(sizeof(((struct ax_procinfo *)0)->f) == 8, "ax_procinfo." #f " must be 8 bytes")
PI4(size); PI4(pid); PI4(ppid); PI4(uid); PI4(gid); PI4(state); PI4(nthreads); PI4(__pad);
PI8(start_ns); PI8(utime_ns); PI8(stime_ns); PI8(rss_bytes);
_Static_assert(sizeof(((struct ax_procinfo *)0)->comm) == 16, "ax_procinfo.comm must be 16 bytes");

int main(void) { return 0; }
