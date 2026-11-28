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
struct ax_ksigaction {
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

#endif /* AX_ABI_TYPES_H */
