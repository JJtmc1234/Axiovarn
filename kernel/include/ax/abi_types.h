/* Axiovarn ABI data layouts, x86-64. Identical to Linux x86-64 kernel ABI layouts.
 * Spec: docs/SYSCALL-ABI.md. Verified (sizeof/offsetof/values) against the host's Linux
 * headers by userspace/tests/abi-check/layout-check.c. Freestanding: needs only <stdint.h>. */
#ifndef AX_ABI_TYPES_H
#define AX_ABI_TYPES_H
#include <stdint.h>

struct ax_timespec { int64_t tv_sec; int64_t tv_nsec; };
struct ax_timeval  { int64_t tv_sec; int64_t tv_usec; };

struct ax_iovec { void *iov_base; uint64_t iov_len; };

/* struct stat as returned by stat/fstat/lstat/newfstatat. 144 bytes. */
struct ax_stat {
    uint64_t st_dev;
    uint64_t st_ino;
    uint64_t st_nlink;
    uint32_t st_mode;
    uint32_t st_uid;
    uint32_t st_gid;
    uint32_t __pad0;
    uint64_t st_rdev;
    int64_t  st_size;
    int64_t  st_blksize;
    int64_t  st_blocks;
    uint64_t st_atime_sec;  uint64_t st_atime_nsec;
    uint64_t st_mtime_sec;  uint64_t st_mtime_nsec;
    uint64_t st_ctime_sec;  uint64_t st_ctime_nsec;
    int64_t  __unused[3];
};

/* uname. 6 fields of 65 bytes. */
#define AX_UTS_LEN 64
struct ax_utsname {
    char sysname[AX_UTS_LEN + 1];
    char nodename[AX_UTS_LEN + 1];
    char release[AX_UTS_LEN + 1];
    char version[AX_UTS_LEN + 1];
    char machine[AX_UTS_LEN + 1];
    char domainname[AX_UTS_LEN + 1];
};

/* Kernel termios (what TCGETS/TCSETS exchange), not glibc's. 36 bytes. */
#define AX_NCCS 19
struct ax_termios {
    uint32_t c_iflag, c_oflag, c_cflag, c_lflag;
    uint8_t  c_line;
    uint8_t  c_cc[AX_NCCS];
};
struct ax_winsize { uint16_t ws_row, ws_col, ws_xpixel, ws_ypixel; };
#define AX_TCGETS     0x5401
#define AX_TCSETS     0x5402
#define AX_TCSETSW    0x5403
#define AX_TCSETSF    0x5404
#define AX_TIOCGWINSZ 0x5413
#define AX_TIOCSWINSZ 0x5414

/* Signals: raw kernel interface used by rt_sigaction (sigsetsize arg must be 8). 32 bytes. */
#define AX_NSIG 64
typedef uint64_t ax_sigset_t;
struct ax_sigaction {
    void    *handler;     /* or SIG_DFL 0 / SIG_IGN 1 */
    uint64_t flags;
    void    *restorer;
    ax_sigset_t mask;
};
/* Minimal siginfo, 128 bytes. Union payload not modelled yet. */
struct ax_siginfo {
    int32_t si_signo;
    int32_t si_errno;
    int32_t si_code;
    int32_t __pad;
    uint8_t _payload[112];
};

/* getdents64 record. d_name is variable length, d_reclen bytes total. */
struct ax_dirent64 {
    uint64_t d_ino;
    int64_t  d_off;
    uint16_t d_reclen;
    uint8_t  d_type;
    char     d_name[];
};

/* Auxiliary vector types (execve stack, W13's contract). */
#define AX_AT_NULL     0
#define AX_AT_IGNORE   1
#define AX_AT_EXECFD   2
#define AX_AT_PHDR     3
#define AX_AT_PHENT    4
#define AX_AT_PHNUM    5
#define AX_AT_PAGESZ   6
#define AX_AT_BASE     7
#define AX_AT_FLAGS    8
#define AX_AT_ENTRY    9
#define AX_AT_NOTELF   10
#define AX_AT_UID      11
#define AX_AT_EUID     12
#define AX_AT_GID      13
#define AX_AT_EGID     14
#define AX_AT_PLATFORM 15
#define AX_AT_HWCAP    16
#define AX_AT_CLKTCK   17
#define AX_AT_SECURE   23
#define AX_AT_RANDOM   25
#define AX_AT_EXECFN   31

/* Flag values used by the first handler set (open, mmap, openat, wait4). */
#define AX_O_RDONLY    0
#define AX_O_WRONLY    1
#define AX_O_RDWR      2
#define AX_O_CREAT     0100
#define AX_O_EXCL      0200
#define AX_O_TRUNC     01000
#define AX_O_APPEND    02000
#define AX_O_NONBLOCK  04000
#define AX_O_DIRECTORY 0200000
#define AX_O_CLOEXEC   02000000
#define AX_O_ACCMODE   03
#define AX_O_NOCTTY    0400
#define AX_O_DSYNC     010000
#define AX_O_DIRECT    040000
#define AX_O_NOFOLLOW  0400000
#define AX_O_NOATIME   01000000
#define AX_O_SYNC      04010000   /* __O_SYNC (04000000) | O_DSYNC */
#define AX_O_PATH      010000000
#define AX_O_TMPFILE   020200000  /* __O_TMPFILE (020000000) | O_DIRECTORY */
#define AX_SEEK_SET    0
#define AX_SEEK_CUR    1
#define AX_SEEK_END    2
#define AX_AT_FDCWD    (-100)
#define AX_PROT_NONE   0
#define AX_PROT_READ   1
#define AX_PROT_WRITE  2
#define AX_PROT_EXEC   4
#define AX_MAP_SHARED    0x01
#define AX_MAP_PRIVATE   0x02
#define AX_MAP_FIXED     0x10
#define AX_MAP_ANONYMOUS 0x20
#define AX_MAP_FIXED_NOREPLACE 0x100000
#define AX_WNOHANG     1
#define AX_WUNTRACED   2

/* DRAFT, NOT CONFIRMED (docs/SYSCALL-ABI.md "ax_procinfo"): record returned by native syscall 4096.
 * Lists all processes not yet reaped, zombies (state 3) included.
 * 80 bytes. No Linux counterpart; layout checked by fixed asserts only. */
struct ax_procinfo {
    uint32_t size;      /* sizeof(record) written by the kernel */
    uint32_t pid;
    uint32_t ppid;
    uint32_t uid;
    uint32_t gid;
    uint32_t state;     /* 0 running, 1 sleeping, 2 stopped, 3 zombie */
    uint32_t nthreads;
    uint32_t __pad;
    uint64_t start_ns;  /* since boot */
    uint64_t utime_ns;
    uint64_t stime_ns;
    uint64_t rss_bytes;
    char     comm[16];
};

/* reboot(magic1, magic2, cmd, arg). Linux values. Axiovarn implements POWER_OFF, HALT, RESTART;
 * the others return -AX_EINVAL (docs/SYSCALL-ABI.md). */
#define AX_REBOOT_MAGIC1         0xfee1dead
#define AX_REBOOT_MAGIC2         672274793
#define AX_REBOOT_MAGIC2A        85072278
#define AX_REBOOT_MAGIC2B        369367448
#define AX_REBOOT_MAGIC2C        537993216
#define AX_REBOOT_CMD_RESTART    0x01234567
#define AX_REBOOT_CMD_HALT       0xCDEF0123
#define AX_REBOOT_CMD_CAD_ON     0x89ABCDEF
#define AX_REBOOT_CMD_CAD_OFF    0x00000000
#define AX_REBOOT_CMD_POWER_OFF  0x4321FEDC
#define AX_REBOOT_CMD_RESTART2   0xA1B2C3D4
#define AX_REBOOT_CMD_SW_SUSPEND 0xD000FCE2
#define AX_REBOOT_CMD_KEXEC      0x45584543

/* st_mode: file type and permission bits (Linux / POSIX values). */
#define AX_S_IFMT   0170000
#define AX_S_IFSOCK 0140000
#define AX_S_IFLNK  0120000
#define AX_S_IFREG  0100000
#define AX_S_IFBLK  0060000
#define AX_S_IFDIR  0040000
#define AX_S_IFCHR  0020000
#define AX_S_IFIFO  0010000
#define AX_S_ISUID  04000
#define AX_S_ISGID  02000
#define AX_S_ISVTX  01000
#define AX_S_IRWXU  0700
#define AX_S_IRUSR  0400
#define AX_S_IWUSR  0200
#define AX_S_IXUSR  0100
#define AX_S_IRWXG  0070
#define AX_S_IRGRP  0040
#define AX_S_IWGRP  0020
#define AX_S_IXGRP  0010
#define AX_S_IRWXO  0007
#define AX_S_IROTH  0004
#define AX_S_IWOTH  0002
#define AX_S_IXOTH  0001
#define AX_S_ISLNK(m)  (((m) & AX_S_IFMT) == AX_S_IFLNK)
#define AX_S_ISREG(m)  (((m) & AX_S_IFMT) == AX_S_IFREG)
#define AX_S_ISDIR(m)  (((m) & AX_S_IFMT) == AX_S_IFDIR)
#define AX_S_ISCHR(m)  (((m) & AX_S_IFMT) == AX_S_IFCHR)
#define AX_S_ISBLK(m)  (((m) & AX_S_IFMT) == AX_S_IFBLK)
#define AX_S_ISFIFO(m) (((m) & AX_S_IFMT) == AX_S_IFIFO)
#define AX_S_ISSOCK(m) (((m) & AX_S_IFMT) == AX_S_IFSOCK)

/* dev_t encoding (glibc/musl makedev, 64-bit): major = bits 8..19 plus bits 32..63 above 12 bits;
 * minor = bits 0..7 plus bits 20..43 (dev >> 12 above 8 bits). Args may be any integer type. */
#define AX_MAJOR(d) ((uint32_t)((((uint64_t)(d) >> 8) & 0xfffULL) | (((uint64_t)(d) >> 32) & ~0xfffULL)))
#define AX_MINOR(d) ((uint32_t)(((uint64_t)(d) & 0xffULL) | (((uint64_t)(d) >> 12) & ~0xffULL)))
#define AX_MKDEV(ma, mi) ((uint64_t)((((uint64_t)(ma) & 0xfffULL) << 8) | (((uint64_t)(ma) & ~0xfffULL) << 32) | \
                                     ((uint64_t)(mi) & 0xffULL) | (((uint64_t)(mi) & ~0xffULL) << 12)))


/* tty ioctl request numbers (asm-generic/ioctls.h). Linux values. */
#define AX_TIOCSCTTY 0x540E
#define AX_TIOCGPGRP 0x540F
#define AX_TIOCSPGRP 0x5410
#define AX_FIONREAD 0x541B
#define AX_TIOCNOTTY 0x5422
#define AX_TIOCGSID 0x5429

/* termios c_iflag. Linux values. */
#define AX_IGNBRK 01
#define AX_BRKINT 02
#define AX_IGNPAR 04
#define AX_PARMRK 010
#define AX_INPCK 020
#define AX_ISTRIP 040
#define AX_INLCR 0100
#define AX_IGNCR 0200
#define AX_ICRNL 0400
#define AX_IUCLC 01000
#define AX_IXON 02000
#define AX_IXANY 04000
#define AX_IXOFF 010000
#define AX_IMAXBEL 020000
#define AX_IUTF8 040000

/* termios c_oflag. Linux values. */
#define AX_OPOST 01
#define AX_OLCUC 02
#define AX_ONLCR 04
#define AX_OCRNL 010
#define AX_ONOCR 020
#define AX_ONLRET 040
#define AX_OFILL 0100
#define AX_OFDEL 0200

/* termios c_cflag (CBAUD = baud mask, B* speeds). Linux values. */
#define AX_CSIZE 060
#define AX_CS5 0
#define AX_CS6 020
#define AX_CS7 040
#define AX_CS8 060
#define AX_CSTOPB 0100
#define AX_CREAD 0200
#define AX_PARENB 0400
#define AX_PARODD 01000
#define AX_HUPCL 02000
#define AX_CLOCAL 04000
#define AX_CBAUD 010017
#define AX_B0 0
#define AX_B9600 015
#define AX_B19200 016
#define AX_B38400 017
#define AX_B57600 010001
#define AX_B115200 010002

/* termios c_lflag. Linux values. */
#define AX_ISIG 01
#define AX_ICANON 02
#define AX_XCASE 04
#define AX_ECHO 010
#define AX_ECHOE 020
#define AX_ECHOK 040
#define AX_ECHONL 0100
#define AX_NOFLSH 0200
#define AX_TOSTOP 0400
#define AX_ECHOCTL 01000
#define AX_ECHOPRT 02000
#define AX_ECHOKE 04000
#define AX_FLUSHO 010000
#define AX_PENDIN 040000
#define AX_IEXTEN 0100000
#define AX_EXTPROC 0200000

/* termios c_cc indexes. Linux values. */
#define AX_VINTR 0
#define AX_VQUIT 1
#define AX_VERASE 2
#define AX_VKILL 3
#define AX_VEOF 4
#define AX_VTIME 5
#define AX_VMIN 6
#define AX_VSWTC 7
#define AX_VSTART 8
#define AX_VSTOP 9
#define AX_VSUSP 10
#define AX_VEOL 11
#define AX_VREPRINT 12
#define AX_VDISCARD 13
#define AX_VWERASE 14
#define AX_VLNEXT 15
#define AX_VEOL2 16

/* signal numbers (x86-64; realtime signals are 32..AX_SIGRTMAX). Linux values. */
#define AX_SIGHUP 1
#define AX_SIGINT 2
#define AX_SIGQUIT 3
#define AX_SIGILL 4
#define AX_SIGTRAP 5
#define AX_SIGABRT 6
#define AX_SIGBUS 7
#define AX_SIGFPE 8
#define AX_SIGKILL 9
#define AX_SIGUSR1 10
#define AX_SIGSEGV 11
#define AX_SIGUSR2 12
#define AX_SIGPIPE 13
#define AX_SIGALRM 14
#define AX_SIGTERM 15
#define AX_SIGSTKFLT 16
#define AX_SIGCHLD 17
#define AX_SIGCONT 18
#define AX_SIGSTOP 19
#define AX_SIGTSTP 20
#define AX_SIGTTIN 21
#define AX_SIGTTOU 22
#define AX_SIGURG 23
#define AX_SIGXCPU 24
#define AX_SIGXFSZ 25
#define AX_SIGVTALRM 26
#define AX_SIGPROF 27
#define AX_SIGWINCH 28
#define AX_SIGIO 29
#define AX_SIGPWR 30
#define AX_SIGSYS 31
#define AX_SIGRTMIN 32

/* sigaction flags. Linux values. */
#define AX_SA_NOCLDSTOP 0x1
#define AX_SA_NOCLDWAIT 0x2
#define AX_SA_SIGINFO 0x4
#define AX_SA_RESTORER 0x4000000
#define AX_SA_ONSTACK 0x8000000
#define AX_SA_RESTART 0x10000000
#define AX_SA_NODEFER 0x40000000
#define AX_SA_RESETHAND 0x80000000

/* rt_sigprocmask 'how'. Linux values. */
#define AX_SIG_BLOCK 0
#define AX_SIG_UNBLOCK 1
#define AX_SIG_SETMASK 2

#define AX_SIGRTMAX 64  /* == AX_NSIG; the uapi SIGRTMAX is _NSIG, not exported to userspace headers */
#define AX_SIG_DFL 0UL
#define AX_SIG_IGN 1UL
#define AX_SIG_ERR (~0UL)

/* mount(2) flags (MS_*): Linux values. */
#define AX_MS_RDONLY 1
#define AX_MS_NOSUID 2
#define AX_MS_NODEV 4
#define AX_MS_NOEXEC 8
#define AX_MS_SYNCHRONOUS 16
#define AX_MS_REMOUNT 32
#define AX_MS_MANDLOCK 64
#define AX_MS_DIRSYNC 128
#define AX_MS_NOSYMFOLLOW 256
#define AX_MS_NOATIME 1024
#define AX_MS_NODIRATIME 2048
#define AX_MS_BIND 4096
#define AX_MS_MOVE 8192
#define AX_MS_REC 16384
#define AX_MS_SILENT 32768
#define AX_MS_RELATIME 2097152
#define AX_MS_STRICTATIME 16777216

/* umount2(2) flags. */
#define AX_MNT_FORCE 1
#define AX_MNT_DETACH 2
#define AX_MNT_EXPIRE 4
#define AX_UMOUNT_NOFOLLOW 8

/* statvfs f_flag / ST_* mount-state bits (glibc values; the kernel uapi has no ST_* names). Note they differ
 * from MS_* above 512 (ST_RELATIME 4096 vs MS_BIND 4096): do not mix the two sets. */
#define AX_ST_RDONLY 1
#define AX_ST_NOSUID 2
#define AX_ST_NODEV 4
#define AX_ST_NOEXEC 8
#define AX_ST_SYNCHRONOUS 16
#define AX_ST_MANDLOCK 64
#define AX_ST_WRITE 128
#define AX_ST_APPEND 256
#define AX_ST_IMMUTABLE 512
#define AX_ST_NOATIME 1024
#define AX_ST_NODIRATIME 2048
#define AX_ST_RELATIME 4096
#define AX_ST_NOSYMFOLLOW 8192

/* statfs(2)/fstatfs(2) result: x86-64 `struct statfs`, 120 bytes (every word is a signed 64-bit `long`). */
struct ax_statfs {
    int64_t f_type;
    int64_t f_bsize;
    int64_t f_blocks;
    int64_t f_bfree;
    int64_t f_bavail;
    int64_t f_files;
    int64_t f_ffree;
    struct { int32_t val[2]; } f_fsid;
    int64_t f_namelen;
    int64_t f_frsize;
    int64_t f_flags;      /* ST_* bits */
    int64_t f_spare[4];
};

/* FAT attribute ioctls (argument: pointer to a uint32_t holding AX_FAT_ATTR_* bits).
 * _IOR('r', 0x10, u32) and _IOW('r', 0x11, u32). */
#define AX_FAT_IOCTL_GET_ATTRIBUTES 0x80047210
#define AX_FAT_IOCTL_SET_ATTRIBUTES 0x40047211
#define AX_FAT_ATTR_RO     0x01
#define AX_FAT_ATTR_HIDDEN 0x02
#define AX_FAT_ATTR_SYS    0x04
#define AX_FAT_ATTR_VOLUME 0x08
#define AX_FAT_ATTR_DIR    0x10
#define AX_FAT_ATTR_ARCH   0x20

/* Generic inode flag ioctls (argument: pointer to a `long`, 8 bytes on x86-64).
 * _IOR('f', 1, long) and _IOW('f', 2, long). FS_IOC_FSGETXATTR/struct fsxattr are NOT defined (not requested). */
#define AX_FS_IOC_GETFLAGS 0x80086601
#define AX_FS_IOC_SETFLAGS 0x40086602

/* poll(2)/ppoll(2). struct pollfd is 8 bytes. */
struct ax_pollfd {
    int32_t fd;
    int16_t events;
    int16_t revents;
};
#define AX_POLLIN 0x0001
#define AX_POLLPRI 0x0002
#define AX_POLLOUT 0x0004
#define AX_POLLERR 0x0008
#define AX_POLLHUP 0x0010
#define AX_POLLNVAL 0x0020
#define AX_POLLRDNORM 0x0040
#define AX_POLLRDBAND 0x0080
#define AX_POLLWRNORM 0x0100
#define AX_POLLWRBAND 0x0200
#define AX_POLLRDHUP 0x2000

/* select(2)/pselect6(2): fd_set is a 1024-bit set, 128 bytes (array of 16 64-bit words). */
#define AX_FD_SETSIZE 1024
typedef struct { uint64_t fds_bits[AX_FD_SETSIZE / 64]; } ax_fd_set;

/* getrusage(2) / wait4 rusage: 144 bytes. */
struct ax_rusage {
    struct ax_timeval ru_utime;
    struct ax_timeval ru_stime;
    int64_t ru_maxrss, ru_ixrss, ru_idrss, ru_isrss, ru_minflt, ru_majflt, ru_nswap,
            ru_inblock, ru_oublock, ru_msgsnd, ru_msgrcv, ru_nsignals, ru_nvcsw, ru_nivcsw;
};
#define AX_RUSAGE_SELF     0
#define AX_RUSAGE_CHILDREN (-1)
#define AX_RUSAGE_THREAD   1

/* gettimeofday(2) second argument. */
struct ax_timezone { int32_t tz_minuteswest; int32_t tz_dsttime; };

/* clock ids for clock_gettime/clock_getres/clock_nanosleep. */
#define AX_CLOCK_REALTIME 0
#define AX_CLOCK_MONOTONIC 1
#define AX_CLOCK_PROCESS_CPUTIME_ID 2
#define AX_CLOCK_THREAD_CPUTIME_ID 3
#define AX_CLOCK_MONOTONIC_RAW 4
#define AX_CLOCK_REALTIME_COARSE 5
#define AX_CLOCK_MONOTONIC_COARSE 6
#define AX_CLOCK_BOOTTIME 7

/* getrandom(2) flags. */
#define AX_GRND_NONBLOCK 0x0001
#define AX_GRND_RANDOM   0x0002
#define AX_GRND_INSECURE 0x0004

/* madvise(2) advice. Linux values. Only the stable common set (0..19); COLD, PAGEOUT, POPULATE_*,
 * COLLAPSE, GUARD_* and the testing-only HWPOISON/SOFT_OFFLINE are not defined. */
#define AX_MADV_NORMAL 0
#define AX_MADV_RANDOM 1
#define AX_MADV_SEQUENTIAL 2
#define AX_MADV_WILLNEED 3
#define AX_MADV_DONTNEED 4
#define AX_MADV_FREE 8
#define AX_MADV_REMOVE 9
#define AX_MADV_DONTFORK 10
#define AX_MADV_DOFORK 11
#define AX_MADV_MERGEABLE 12
#define AX_MADV_UNMERGEABLE 13
#define AX_MADV_HUGEPAGE 14
#define AX_MADV_NOHUGEPAGE 15
#define AX_MADV_DONTDUMP 16
#define AX_MADV_DODUMP 17
#define AX_MADV_WIPEONFORK 18
#define AX_MADV_KEEPONFORK 19

/* mremap(2) flags. */
#define AX_MREMAP_MAYMOVE 1
#define AX_MREMAP_FIXED 2
#define AX_MREMAP_DONTUNMAP 4

/* msync(2) flags. NAMING: these are AX_MSYNC_*, NOT AX_MS_*. The AX_MS_ prefix is the MOUNT flag set above
 * (AX_MS_RDONLY is 1, like Linux's MS_ASYNC is 1): the Linux names MS_ASYNC/MS_INVALIDATE/MS_SYNC are
 * deliberately not carried over, to avoid confusing msync flags with mount flags. */
#define AX_MSYNC_ASYNC 1
#define AX_MSYNC_INVALIDATE 2
#define AX_MSYNC_SYNC 4

/* More ioctls. FIONBIO/FIOCLEX/FIONCLEX take their argument per Linux (FIONBIO: pointer to int). */
#define AX_FIONBIO  0x5421
#define AX_FIONCLEX 0x5450
#define AX_FIOCLEX  0x5451

/* termios2 (TCGETS2 family): kernel struct termios2, 44 bytes = struct ax_termios plus two speed words.
 * Request numbers are _IOR/_IOW('T', 0x2A..0x2D, struct termios2), so they encode the size 44 (0x2c). */
struct ax_termios2 {
    uint32_t c_iflag, c_oflag, c_cflag, c_lflag;
    uint8_t  c_line;
    uint8_t  c_cc[AX_NCCS];
    uint32_t c_ispeed;
    uint32_t c_ospeed;
};
#define AX_TCGETS2 0x802C542A
#define AX_TCSETS2 0x402C542B
#define AX_TCSETSW2 0x402C542C
#define AX_TCSETSF2 0x402C542D

/* *at() syscall flags (fstatat/newfstatat, openat family, unlinkat, faccessat, linkat). Linux values.
 * AX_AT_FDCWD is above. NOTE: the auxv types above also use the AX_AT_ prefix (AX_AT_PHDR...): they are a
 * different namespace of values, used only in the auxiliary vector. AX_AT_EACCESS and AX_AT_REMOVEDIR are both
 * 0x200 on purpose (faccessat vs unlinkat). statx, renameat2, handle and AT_RECURSIVE flags are NOT defined
 * (no such syscall is in the subset). */
#define AX_AT_SYMLINK_NOFOLLOW 0x100
#define AX_AT_SYMLINK_FOLLOW 0x400
#define AX_AT_NO_AUTOMOUNT 0x800
#define AX_AT_EMPTY_PATH 0x1000
#define AX_AT_EACCESS 0x200
#define AX_AT_REMOVEDIR 0x200

/* getdents64 d_type values. */
#define AX_DT_UNKNOWN 0
#define AX_DT_FIFO 1
#define AX_DT_CHR 2
#define AX_DT_DIR 4
#define AX_DT_BLK 6
#define AX_DT_REG 8
#define AX_DT_LNK 10
#define AX_DT_SOCK 12
#define AX_DT_WHT 14

/* futex(2) op codes and flags. Only WAIT, WAKE and the two modifier flags are defined (what the T014 tests and a
 * minimal pthread need); REQUEUE, *_PI, *_BITSET, WAKE_OP etc. are NOT defined (no handler planned yet). The op word
 * is (cmd | flags); cmd is the low 7 bits. */
#define AX_FUTEX_WAIT 0
#define AX_FUTEX_WAKE 1
#define AX_FUTEX_PRIVATE_FLAG 128
#define AX_FUTEX_CLOCK_REALTIME 256

/* arch_prctl(2) codes (x86-64). Only the FS/GS base codes; CPUID, XCOMP, tagged-address and shadow-stack codes are not defined. */
#define AX_ARCH_SET_GS 0x1001
#define AX_ARCH_SET_FS 0x1002
#define AX_ARCH_GET_FS 0x1003
#define AX_ARCH_GET_GS 0x1004

/* flock(2) operations. LOCK_MAND/READ/WRITE/RW (obsolete mandatory locks) are not defined. */
#define AX_LOCK_SH 1
#define AX_LOCK_EX 2
#define AX_LOCK_NB 4
#define AX_LOCK_UN 8

/* sigaltstack(2): kernel stack_t on x86-64, 24 bytes (pointer, int + 4 bytes padding, size). SS_AUTODISARM is not defined.
 * AX_SIGSTKSZ is not defined: glibc makes it a runtime value, the kernel header's 8192 is the legacy constant. */
#define AX_SS_ONSTACK 1
#define AX_SS_DISABLE 2
#define AX_MINSIGSTKSZ 2048
struct ax_stack_t {
    uint64_t ss_sp;
    int32_t  ss_flags;
    int32_t  ss_pad;
    uint64_t ss_size;
};

/* getrlimit/setrlimit/prlimit64: resource numbers (x86-64 / generic), struct rlimit (kernel: two unsigned longs = 16 bytes,
 * same layout as struct rlimit64) and the unlimited value. */
#define AX_RLIMIT_CPU 0
#define AX_RLIMIT_FSIZE 1
#define AX_RLIMIT_DATA 2
#define AX_RLIMIT_STACK 3
#define AX_RLIMIT_CORE 4
#define AX_RLIMIT_RSS 5
#define AX_RLIMIT_NPROC 6
#define AX_RLIMIT_NOFILE 7
#define AX_RLIMIT_MEMLOCK 8
#define AX_RLIMIT_AS 9
#define AX_RLIMIT_LOCKS 10
#define AX_RLIMIT_SIGPENDING 11
#define AX_RLIMIT_MSGQUEUE 12
#define AX_RLIMIT_NICE 13
#define AX_RLIMIT_RTPRIO 14
#define AX_RLIMIT_RTTIME 15
#define AX_RLIM_NLIMITS 16
#define AX_RLIM_INFINITY (~0ULL)
struct ax_rlimit {
    uint64_t rlim_cur;
    uint64_t rlim_max;
};

/* clock_nanosleep flag. */
#define AX_TIMER_ABSTIME 1

/* wait4 status word decoding (the layout the kernel stores: low 7 bits termination signal, 0x7f = stopped,
 * bit 7 core dump, bits 8..15 exit code or stop signal). The status argument is evaluated more than once. */
#define AX_WIFEXITED(s)   (((s) & 0x7f) == 0)
#define AX_WEXITSTATUS(s) (((s) >> 8) & 0xff)
#define AX_WIFSIGNALED(s) (((s) & 0x7f) != 0 && ((s) & 0x7f) != 0x7f)
#define AX_WTERMSIG(s)    ((s) & 0x7f)
#define AX_WIFSTOPPED(s)  (((s) & 0xff) == 0x7f)
#define AX_WSTOPSIG(s)    (((s) >> 8) & 0xff)
#define AX_WCOREDUMP(s)   ((s) & 0x80)

/* More mmap flags (Linux x86-64 values; MAP_HUGETLB, MAP_LOCKED, MAP_NONBLOCK etc. are not defined). */
#define AX_MAP_GROWSDOWN 0x0100
#define AX_MAP_NORESERVE 0x4000
#define AX_MAP_POPULATE 0x8000
#define AX_MAP_STACK 0x20000

/* fcntl(2) commands (the common set; locking, lease, notify and pipe-size commands are not defined). */
#define AX_F_DUPFD 0
#define AX_F_GETFD 1
#define AX_F_SETFD 2
#define AX_F_GETFL 3
#define AX_F_SETFL 4
#define AX_F_DUPFD_CLOEXEC 1030
#define AX_FD_CLOEXEC 1

/* access(2)/faccessat(2) modes. */
#define AX_F_OK 0
#define AX_R_OK 4
#define AX_W_OK 2
#define AX_X_OK 1

/* clone(2) flags (Linux values). Only the flags a minimal fork/thread implementation looks at are defined; the
 * semantics of which combinations are accepted are NOT specified here (the clone handler decides). */
#define AX_CLONE_VM 0x00000100
#define AX_CLONE_FS 0x00000200
#define AX_CLONE_FILES 0x00000400
#define AX_CLONE_SIGHAND 0x00000800
#define AX_CLONE_THREAD 0x00010000
#define AX_CLONE_SYSVSEM 0x00040000        /* musl pthread_create passes it (src/thread/pthread_create.c:243-245, musl 1.2.6) */
#define AX_CLONE_SETTLS 0x00080000
#define AX_CLONE_PARENT_SETTID 0x00100000
#define AX_CLONE_CHILD_CLEARTID 0x00200000
#define AX_CLONE_DETACHED 0x00400000       /* obsolete in Linux (ignored since 2.5.x) but musl still sets it: must be accepted */
#define AX_CLONE_CHILD_SETTID 0x01000000

/* times(2): struct tms, four clock_t (long) values in clock ticks, 32 bytes. */
struct ax_tms {
    int64_t tms_utime;
    int64_t tms_stime;
    int64_t tms_cutime;
    int64_t tms_cstime;
};

#endif /* AX_ABI_TYPES_H */
