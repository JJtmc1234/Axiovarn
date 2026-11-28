/* SPDX-License-Identifier: GPL-3.0-only */
/* First handler set. Argument validation lives here; real work goes through ax_syscall_ops_t. */
#include <ax/syscall_dispatch.h>

extern const ax_syscall_ops_t *ax_ops;
#define OPS (ax_ops)
#define ENOSYS_R AX_ERR(AX_ENOSYS)

/* fd routing for read/write (see ax_syscall_ops_t.fds_bound) */
static int64_t be_write(uint64_t fd, const void *k, size_t n)
{
    if (fd > 0x7fffffffu) return AX_ERR(AX_EBADF);
    if (!OPS->fds_bound && (fd == 1 || fd == 2))
        return OPS->console_write ? OPS->console_write(k, n) : ENOSYS_R;
    if (OPS->fd_write) return OPS->fd_write((int64_t)fd, k, n);
    return OPS->fds_bound ? ENOSYS_R : AX_ERR(AX_EBADF);
}
static int64_t be_read(uint64_t fd, void *k, size_t n)
{
    if (fd > 0x7fffffffu) return AX_ERR(AX_EBADF);
    if (!OPS->fds_bound && fd == 0)
        return OPS->console_read ? OPS->console_read(k, n) : ENOSYS_R;
    if (OPS->fd_read) return OPS->fd_read((int64_t)fd, k, n);
    return OPS->fds_bound ? ENOSYS_R : AX_ERR(AX_EBADF);
}

static ax_sysret_t write_fd(uint64_t fd, uint64_t ubuf, uint64_t n)
{
    char kbuf[AX_IO_CHUNK];
    int64_t total = 0;
    if (!OPS) return ENOSYS_R;
    if (!ax_user_range_ok(ubuf, n)) return AX_ERR(AX_EFAULT);
    if (n == 0) { /* still validates the fd, as Linux */
        static const char probe = 0;           /* zero-length write: never dereferenced, but defined */
        int64_t r = be_write(fd, &probe, 0);
        return r < 0 ? r : 0;
    }
    while (n) {
        size_t c = n > AX_IO_CHUNK ? AX_IO_CHUNK : (size_t)n;
        int64_t w;
        if (ax_copy_from_user(kbuf, ubuf, c) < 0)
            return total ? total : AX_ERR(AX_EFAULT);
        w = be_write(fd, kbuf, c);
        if (w < 0) return total ? total : w;
        if ((uint64_t)w > c) w = (int64_t)c; /* never trust a backend count beyond what was offered */
        total += w; ubuf += (uint64_t)w; n -= (uint64_t)w;
        if ((size_t)w < c) break; /* short write: report what was done */
    }
    return total;
}

ax_sysret_t ax_do_write(const ax_syscall_frame_t *f)
{
    return write_fd(f->arg[0], f->arg[1], f->arg[2]);
}

/* writev: iovec = { u64 base; u64 len }. musl printf uses it. Each entry is copied
 * in separately (never trust the array twice). Limits as Linux: 1024 entries,
 * total must fit in int64. An error after some bytes returns the bytes written. */
ax_sysret_t ax_do_writev(const ax_syscall_frame_t *f)
{
    uint64_t fd = f->arg[0], uiov = f->arg[1], cnt = f->arg[2];
    int64_t total = 0;
    if (!OPS) return ENOSYS_R;
    if (cnt > 1024) return AX_ERR(AX_EINVAL);
    if (cnt && !ax_user_range_ok(uiov, cnt * 16)) return AX_ERR(AX_EFAULT);
    { char probe = 0; int64_t pr = be_write(fd, &probe, 0); if (pr < 0) return pr; } /* fd/backend check first */
    for (uint64_t i = 0; i < cnt; i++) {
        uint64_t iov[2];
        int64_t r;
        if (ax_copy_from_user(iov, uiov + i * 16, 16) < 0)
            return total ? total : AX_ERR(AX_EFAULT);
        if (iov[1] > (uint64_t)INT64_MAX - (uint64_t)total) return total ? total : AX_ERR(AX_EINVAL);
        if (iov[1] == 0) continue;
        r = write_fd(fd, iov[0], iov[1]);
        if (r < 0) return total ? total : r;
        total += r;
        if ((uint64_t)r < iov[1]) break; /* short write ends the call */
    }
    return total;
}

static ax_sysret_t do_pipe(uint64_t upfd, uint64_t flags)
{
    int kfds[2];
    int64_t r;
    if (!OPS || !OPS->pipe2) return ENOSYS_R;
    if (flags & ~(uint64_t)(AX_O_CLOEXEC | AX_O_NONBLOCK | AX_O_DIRECT)) return AX_ERR(AX_EINVAL);
    if (!ax_user_range_ok(upfd, sizeof kfds)) return AX_ERR(AX_EFAULT);
    kfds[0] = kfds[1] = -1;
    r = OPS->pipe2(kfds, flags);
    if (r < 0) return r;
    if (ax_copy_to_user(upfd, kfds, sizeof kfds) < 0) {
        if (OPS->fd_close) { (void)OPS->fd_close(kfds[0]); (void)OPS->fd_close(kfds[1]); }
        return AX_ERR(AX_EFAULT);
    }
    return 0;
}
ax_sysret_t ax_do_pipe(const ax_syscall_frame_t *f) { return do_pipe(f->arg[0], 0); }
ax_sysret_t ax_do_pipe2(const ax_syscall_frame_t *f) { return do_pipe(f->arg[0], f->arg[1]); }

ax_sysret_t ax_do_dup3(const ax_syscall_frame_t *f)
{
    int64_t o = (int64_t)(int32_t)f->arg[0], n = (int64_t)(int32_t)f->arg[1];
    uint64_t fl = f->arg[2];
    if (fl & ~(uint64_t)AX_O_CLOEXEC) return AX_ERR(AX_EINVAL);
    if (o == n) return AX_ERR(AX_EINVAL);              /* unlike dup2 */
    if (OPS && OPS->dup3) return OPS->dup3(o, n, fl);
    if (fl == 0 && OPS && OPS->dup2) return OPS->dup2(o, n);
    return ENOSYS_R;
}

/* Native 4096 ax_procinfo(after_pid, buf, buf_bytes, flags). W01 DRAFT ABI, not confirmed by Archie/JJ. */
ax_sysret_t ax_do_procinfo(const ax_syscall_frame_t *f)
{
    if (!OPS || !OPS->procinfo) return ENOSYS_R;
    if (f->arg[3] != 0 || f->arg[0] > 0xFFFFFFFFu) return AX_ERR(AX_EINVAL);
    if (!ax_user_range_ok(f->arg[1], f->arg[2])) return AX_ERR(AX_EFAULT);
    return OPS->procinfo((uint32_t)f->arg[0], f->arg[1], f->arg[2], f->arg[3]);
}

ax_sysret_t ax_do_reboot(const ax_syscall_frame_t *f)
{
    uint32_t m1 = (uint32_t)f->arg[0], m2 = (uint32_t)f->arg[1], cmd = (uint32_t)f->arg[2];
    int how;
    if (m1 != (uint32_t)AX_REBOOT_MAGIC1) return AX_ERR(AX_EINVAL);
    if (m2 != (uint32_t)AX_REBOOT_MAGIC2 && m2 != (uint32_t)AX_REBOOT_MAGIC2A &&
        m2 != (uint32_t)AX_REBOOT_MAGIC2B && m2 != (uint32_t)AX_REBOOT_MAGIC2C) return AX_ERR(AX_EINVAL);
    if (cmd == (uint32_t)AX_REBOOT_CMD_POWER_OFF) how = AX_SHUTDOWN_POWEROFF;
    else if (cmd == (uint32_t)AX_REBOOT_CMD_HALT) how = AX_SHUTDOWN_HALT;
    else if (cmd == (uint32_t)AX_REBOOT_CMD_RESTART) how = AX_SHUTDOWN_RESTART;
    else return AX_ERR(AX_EINVAL); /* CAD on/off, RESTART2, SW_SUSPEND, KEXEC unsupported */
    if (!OPS || !OPS->shutdown) return ENOSYS_R;
    return OPS->shutdown(how, (int)(uint32_t)f->arg[3]);
}

ax_sysret_t ax_do_lseek(const ax_syscall_frame_t *f)
{
    if (!OPS || !OPS->lseek) return ENOSYS_R;
    if (f->arg[0] > 0x7fffffffu) return AX_ERR(AX_EBADF);
    if ((uint32_t)f->arg[2] > 4) return AX_ERR(AX_EINVAL);   /* SEEK_SET..SEEK_HOLE; backend refines */
    return OPS->lseek((int64_t)f->arg[0], (int64_t)f->arg[1], (int)(uint32_t)f->arg[2]);
}

ax_sysret_t ax_do_getdents64(const ax_syscall_frame_t *f)
{
    char kbuf[AX_IO_CHUNK];
    uint64_t ubuf = f->arg[1], cnt = f->arg[2];
    int64_t r;
    if (!OPS || !OPS->getdents64) return ENOSYS_R;
    if (f->arg[0] > 0x7fffffffu) return AX_ERR(AX_EBADF);
    if (!ax_user_range_ok(ubuf, cnt)) return AX_ERR(AX_EFAULT);
    if (cnt > AX_IO_CHUNK) cnt = AX_IO_CHUNK;   /* one bounce buffer per call; callers loop */
    r = OPS->getdents64((int64_t)f->arg[0], kbuf, (size_t)cnt);
    if (r <= 0) return r;
    if ((uint64_t)r > cnt) return AX_ERR(AX_EINVAL); /* backend bug: refuse rather than copy garbage */
    return ax_copy_to_user(ubuf, kbuf, (size_t)r) < 0 ? AX_ERR(AX_EFAULT) : r;
}

ax_sysret_t ax_do_mkdir(const ax_syscall_frame_t *f)
{
    char kpath[AX_PATH_MAX];
    int64_t n;
    if (!OPS || !OPS->mkdir) return ENOSYS_R;
    n = ax_strncpy_from_user(kpath, f->arg[0], sizeof kpath);
    if (n < 0) return n;
    if (n == 0) return AX_ERR(AX_ENOENT);
    return OPS->mkdir(kpath, f->arg[1]);
}

ax_sysret_t ax_do_fcntl(const ax_syscall_frame_t *f)
{
    uint32_t cmd = (uint32_t)f->arg[1];
    if (!OPS || !OPS->fcntl) return ENOSYS_R;
    if (f->arg[0] > 0x7fffffffu) return AX_ERR(AX_EBADF);
    switch (cmd) {
    case AX_F_DUPFD: case AX_F_DUPFD_CLOEXEC:
        if (f->arg[2] > 0x7fffffffu) return AX_ERR(AX_EINVAL); /* min fd */
        break;
    case AX_F_GETFD: case AX_F_SETFD: case AX_F_GETFL: case AX_F_SETFL:
        break;
    default:
        return AX_ERR(AX_EINVAL); /* locks, F_SETOWN, F_GETPIPE_SZ ... not supported */
    }
    return OPS->fcntl((int64_t)f->arg[0], cmd, f->arg[2]);
}

static ax_sysret_t getid_do(int which) { return (OPS && OPS->getid) ? OPS->getid(which) : ENOSYS_R; }
ax_sysret_t ax_do_getuid(const ax_syscall_frame_t *f)  { (void)f; return getid_do(AX_ID_UID); }
ax_sysret_t ax_do_geteuid(const ax_syscall_frame_t *f) { (void)f; return getid_do(AX_ID_EUID); }
ax_sysret_t ax_do_getgid(const ax_syscall_frame_t *f)  { (void)f; return getid_do(AX_ID_GID); }
ax_sysret_t ax_do_getegid(const ax_syscall_frame_t *f) { (void)f; return getid_do(AX_ID_EGID); }

ax_sysret_t ax_do_umask(const ax_syscall_frame_t *f)
{
    return (OPS && OPS->umask) ? OPS->umask(f->arg[0] & 0777) : ENOSYS_R;
}
ax_sysret_t ax_do_setuid(const ax_syscall_frame_t *f)
{
    if (!OPS || !OPS->setuid) return ENOSYS_R;
    if ((uint32_t)f->arg[0] == 0xFFFFFFFFu) return AX_ERR(AX_EINVAL);
    return OPS->setuid((uint32_t)f->arg[0]);
}
ax_sysret_t ax_do_setgid(const ax_syscall_frame_t *f)
{
    if (!OPS || !OPS->setgid) return ENOSYS_R;
    if ((uint32_t)f->arg[0] == 0xFFFFFFFFu) return AX_ERR(AX_EINVAL);
    return OPS->setgid((uint32_t)f->arg[0]);
}

/* stat family: one backend, three entry points. */
static ax_sysret_t statat(int64_t dirfd, uint64_t upath, uint64_t ubuf, int flags)
{
    char kpath[AX_PATH_MAX], kst[AX_STAT_SIZE];
    int64_t n, r;
    if (!OPS || !OPS->fstatat) return ENOSYS_R;
    if (flags & ~(AX_AT_SYMLINK_NOFOLLOW | AX_AT_NO_AUTOMOUNT | AX_AT_EMPTY_PATH)) return AX_ERR(AX_EINVAL);
    if (!ax_user_range_ok(ubuf, AX_STAT_SIZE)) return AX_ERR(AX_EFAULT);
    if (upath == 0 && (flags & AX_AT_EMPTY_PATH)) { kpath[0] = '\0'; n = 0; }
    else n = ax_strncpy_from_user(kpath, upath, sizeof kpath);
    if (n < 0) return n;
    if (n == 0 && !(flags & AX_AT_EMPTY_PATH)) return AX_ERR(AX_ENOENT);
    for (size_t i = 0; i < sizeof kst; i++) kst[i] = 0;
    r = OPS->fstatat(dirfd, kpath, kst, sizeof kst, flags);
    if (r < 0) return r;
    return ax_copy_to_user(ubuf, kst, sizeof kst) < 0 ? AX_ERR(AX_EFAULT) : 0;
}
ax_sysret_t ax_do_stat(const ax_syscall_frame_t *f)  { return statat(AX_AT_FDCWD, f->arg[0], f->arg[1], 0); }
ax_sysret_t ax_do_lstat(const ax_syscall_frame_t *f) { return statat(AX_AT_FDCWD, f->arg[0], f->arg[1], AX_AT_SYMLINK_NOFOLLOW); }
ax_sysret_t ax_do_newfstatat(const ax_syscall_frame_t *f)
{
    if (f->arg[3] > 0xFFFFFFFFu) return AX_ERR(AX_EINVAL);
    return statat((int64_t)(int32_t)f->arg[0], f->arg[1], f->arg[2], (int)(uint32_t)f->arg[3]);
}

ax_sysret_t ax_do_getcwd(const ax_syscall_frame_t *f)
{
    char kbuf[AX_PATH_MAX];
    uint64_t ubuf = f->arg[0], size = f->arg[1];
    int64_t r;
    if (!OPS || !OPS->getcwd) return ENOSYS_R;
    if (size == 0) return AX_ERR(AX_ERANGE);
    if (size > AX_PATH_MAX) size = AX_PATH_MAX;
    if (!ax_user_range_ok(ubuf, size)) return AX_ERR(AX_EFAULT);
    r = OPS->getcwd(kbuf, (size_t)size);
    if (r <= 0) return r < 0 ? r : AX_ERR(AX_EINVAL);   /* a length of 0 cannot include the NUL: backend bug */
    if ((uint64_t)r > size) return AX_ERR(AX_EINVAL);    /* refuse rather than copy garbage */
    return ax_copy_to_user(ubuf, kbuf, (size_t)r) < 0 ? AX_ERR(AX_EFAULT) : r;
}

ax_sysret_t ax_do_chdir(const ax_syscall_frame_t *f)
{
    char kpath[AX_PATH_MAX];
    int64_t n;
    if (!OPS || !OPS->chdir) return ENOSYS_R;
    n = ax_strncpy_from_user(kpath, f->arg[0], sizeof kpath);
    if (n < 0) return n;
    if (n == 0) return AX_ERR(AX_ENOENT);
    return OPS->chdir(kpath);
}

/* vfork == fork today (L05 decision): a correct vfork child only execs or exits, so a copy-on-fork child is
 * a POSIX-permitted implementation. What it does NOT give: the parent is not suspended and memory is not
 * shared. Revisit with CLONE_VFORK once W11/W08 can suspend the parent. */
ax_sysret_t ax_do_vfork(const ax_syscall_frame_t *f)
{
    return (OPS && OPS->fork) ? OPS->fork(f) : ENOSYS_R;
}

ax_sysret_t ax_do_unlink(const ax_syscall_frame_t *f)
{
    char kpath[AX_PATH_MAX];
    int64_t n;
    if (!OPS || !OPS->unlink) return ENOSYS_R;
    n = ax_strncpy_from_user(kpath, f->arg[0], sizeof kpath);
    if (n < 0) return n;
    if (n == 0) return AX_ERR(AX_ENOENT);
    return OPS->unlink(kpath);
}

ax_sysret_t ax_do_read(const ax_syscall_frame_t *f)
{
    uint64_t fd = f->arg[0], ubuf = f->arg[1], n = f->arg[2];
    char kbuf[AX_IO_CHUNK];
    int64_t total = 0;
    if (!OPS) return ENOSYS_R;
    if (!ax_user_range_ok(ubuf, n)) return AX_ERR(AX_EFAULT);
    if (n == 0) { int64_t r = be_read(fd, kbuf, 0); return r < 0 ? r : 0; }
    while (n) {
        size_t c = n > AX_IO_CHUNK ? AX_IO_CHUNK : (size_t)n;
        int64_t r = be_read(fd, kbuf, c);
        if (r < 0) return total ? total : r;
        if (r == 0) break;
        if ((uint64_t)r > c) r = (int64_t)c;
        if (ax_copy_to_user(ubuf, kbuf, (size_t)r) < 0)
            return total ? total : AX_ERR(AX_EFAULT);
        total += r; ubuf += (uint64_t)r; n -= (uint64_t)r;
        if ((size_t)r < c) break; /* short read: return what is available */
    }
    return total;
}

ax_sysret_t ax_do_getpid(const ax_syscall_frame_t *f)
{
    (void)f;
    return (OPS && OPS->getpid) ? OPS->getpid() : ENOSYS_R;
}

/* exit/exit_group. OPS->exit(status & 0xFF, whole) must NOT return (ops contract, syscall_dispatch.h). Slot NULL -> -ENOSYS.
 * If a backend returns anyway that is a backend bug, and the dispatcher reports -ENOSYS to ring 3 (there is nothing sensible to
 * resume; Linux's exit never returns either). The boot table's slot (boot_ops.c, boot-only init exit) halts or ends the QEMU run. */
static ax_sysret_t do_exit(const ax_syscall_frame_t *f, int whole)
{
    if (!OPS || !OPS->exit) return ENOSYS_R;
    OPS->exit((int)(f->arg[0] & 0xFF), whole); /* Linux keeps the low 8 bits */
    return ENOSYS_R; /* not reached if the backend honours its contract */
}
ax_sysret_t ax_do_exit(const ax_syscall_frame_t *f) { return do_exit(f, 0); }
ax_sysret_t ax_do_exit_group(const ax_syscall_frame_t *f) { return do_exit(f, 1); }

ax_sysret_t ax_do_close(const ax_syscall_frame_t *f)
{
    return (OPS && OPS->fd_close) ? OPS->fd_close((int64_t)f->arg[0]) : AX_ERR(AX_EBADF);
}

ax_sysret_t ax_do_open(const ax_syscall_frame_t *f)
{
    char kpath[AX_PATH_MAX];
    int64_t n;
    if (!OPS || !OPS->open) return ENOSYS_R;
    n = ax_strncpy_from_user(kpath, f->arg[0], sizeof kpath);
    if (n < 0) return n;
    if (n == 0) return AX_ERR(AX_ENOENT);
    return OPS->open(kpath, f->arg[1], f->arg[2]);
}

ax_sysret_t ax_do_brk(const ax_syscall_frame_t *f)
{
    if (!OPS || !OPS->brk) return ENOSYS_R;
    if (f->arg[0] >= AX_USER_TOP) return OPS->brk(0); /* unchanged break, Linux ABI */
    return OPS->brk(f->arg[0]);
}

ax_sysret_t ax_do_mmap(const ax_syscall_frame_t *f)
{
    uint64_t addr = f->arg[0], len = f->arg[1], flags = f->arg[3];
    if (!OPS || !OPS->mmap) return ENOSYS_R;
    if (len == 0) return AX_ERR(AX_EINVAL);
    if (flags & (AX_MAP_FIXED | AX_MAP_FIXED_NOREPLACE)) {
        /* PROBED on the host (Linux 7.2.15, unprivileged): FIXED unaligned -> EINVAL, FIXED below mmap_min_addr (incl. 0) -> EPERM,
         * FIXED in the kernel half / out of range -> ENOMEM. The ORDER of these checks for an address that is both unaligned and
         * low/out of range is BELIEVED (alignment first), not probed. */
        if (addr & 0xFFFULL) return AX_ERR(AX_EINVAL);
        if (addr < AX_USER_RANGE_MIN) return AX_ERR(AX_EPERM);
        if (!ax_user_range_ok(addr, len)) return AX_ERR(AX_ENOMEM);
    } else if (addr && !ax_user_range_ok(addr, len)) {
        addr = 0;   /* PROBED: a non-FIXED hint is advisory; an unusable one (low, unaligned, kernel half, past the top) is ignored and the kernel chooses */
    }
    return OPS->mmap(addr, len, f->arg[2], flags, (int64_t)f->arg[4], f->arg[5]);
}

ax_sysret_t ax_do_fork(const ax_syscall_frame_t *f)
{
    return (OPS && OPS->fork) ? OPS->fork(f) : ENOSYS_R;
}

ax_sysret_t ax_do_clone(const ax_syscall_frame_t *f)
{
    return (OPS && OPS->clone) ? OPS->clone(f) : ENOSYS_R;
}

ax_sysret_t ax_do_execve(const ax_syscall_frame_t *f)
{
    char kpath[AX_PATH_MAX];
    int64_t n;
    if (!OPS || !OPS->execve) return ENOSYS_R;
    n = ax_strncpy_from_user(kpath, f->arg[0], sizeof kpath);
    if (n < 0) return n;
    if (n == 0) return AX_ERR(AX_ENOENT);
    /* argv/envp copy-in and limits belong to the loader (W13); validated there. */
    return OPS->execve(kpath, f->arg[1], f->arg[2], f);
}

ax_sysret_t ax_do_wait4(const ax_syscall_frame_t *f)
{
    int st = 0;
    int64_t r;
    uint64_t uws = f->arg[1], urus = f->arg[3];
    if (!OPS || !OPS->wait4) return ENOSYS_R;
    if (uws && !ax_user_range_ok(uws, sizeof st)) return AX_ERR(AX_EFAULT);
    if (urus && !ax_user_range_ok(urus, 144)) return AX_ERR(AX_EFAULT); /* struct rusage */
    r = OPS->wait4((int64_t)f->arg[0], &st, f->arg[2]);
    if (r > 0) {
        if (uws && ax_copy_to_user(uws, &st, sizeof st) < 0) return AX_ERR(AX_EFAULT);
        if (urus) { /* rusage accounting not implemented: zero-filled, documented */
            char z[144]; for (size_t i = 0; i < sizeof z; i++) z[i] = 0;
            if (ax_copy_to_user(urus, z, sizeof z) < 0) return AX_ERR(AX_EFAULT);
        }
    }
    return r;
}

ax_sysret_t ax_do_getppid(const ax_syscall_frame_t *f)
{
    (void)f;
    return (OPS && OPS->getppid) ? OPS->getppid() : ENOSYS_R;
}
ax_sysret_t ax_do_dup(const ax_syscall_frame_t *f)
{
    return (OPS && OPS->dup) ? OPS->dup((int64_t)f->arg[0]) : AX_ERR(AX_EBADF);
}
ax_sysret_t ax_do_dup2(const ax_syscall_frame_t *f)
{
    return (OPS && OPS->dup2) ? OPS->dup2((int64_t)f->arg[0], (int64_t)f->arg[1]) : AX_ERR(AX_EBADF);
}

ax_sysret_t ax_do_openat(const ax_syscall_frame_t *f)
{
    char kpath[AX_PATH_MAX];
    int64_t n, dirfd = (int64_t)(int32_t)f->arg[0]; /* dirfd is an int */
    if (!OPS || (!OPS->openat && !OPS->open)) return ENOSYS_R;
    n = ax_strncpy_from_user(kpath, f->arg[1], sizeof kpath);
    if (n < 0) return n;
    if (n == 0) return AX_ERR(AX_ENOENT);
    if (OPS->openat) return OPS->openat(dirfd, kpath, f->arg[2], f->arg[3]);
    if (dirfd == AX_AT_FDCWD || kpath[0] == '/') return OPS->open(kpath, f->arg[2], f->arg[3]);
    return ENOSYS_R; /* relative path to a real dirfd needs the openat backend */
}

ax_sysret_t ax_do_fstat(const ax_syscall_frame_t *f)
{
    char k[AX_STAT_SIZE];
    int64_t r;
    if (!OPS || !OPS->fstat) return ENOSYS_R;
    if (!ax_user_range_ok(f->arg[1], AX_STAT_SIZE)) return AX_ERR(AX_EFAULT);
    for (size_t i = 0; i < sizeof k; i++) k[i] = 0;
    r = OPS->fstat((int64_t)f->arg[0], k, sizeof k);
    if (r < 0) return r;
    return ax_copy_to_user(f->arg[1], k, sizeof k) < 0 ? AX_ERR(AX_EFAULT) : 0;
}

/* Linux struct termios as used by TCGETS: 4 x u32, c_line, c_cc[19] = 36 bytes.
 * Default is cooked mode: ICRNL | OPOST|ONLCR | CS8|CREAD | ISIG|ICANON|ECHO. */
static void default_termios(uint8_t t[36])
{
    static const uint32_t fl[4] = { 0x0100, 0x0005, 0x00B0, 0x000B };
    for (int i = 0; i < 36; i++) t[i] = 0;
    for (int i = 0; i < 4; i++) for (int b = 0; b < 4; b++) t[i * 4 + b] = (uint8_t)(fl[i] >> (8 * b));
    t[17 + 0] = 3;    /* VINTR ^C */
    t[17 + 1] = 28;   /* VQUIT */
    t[17 + 2] = 127;  /* VERASE */
    t[17 + 3] = 21;   /* VKILL ^U */
    t[17 + 4] = 4;    /* VEOF ^D */
    t[17 + 6] = 1;    /* VMIN */
}

/* ioctl request classes. Legacy 0x54xx numbers carry no _IOC dir/size bits, so they are listed explicitly;
 * everything else is decoded from the _IOC bits. See ax_syscall_ops_t.ioctl for the contract of each class. */
enum { IOC_NOARG, IOC_BYVAL, IOC_IN, IOC_OUT, IOC_INOUT };
static const struct { uint32_t cmd; uint8_t kind; uint8_t size; } ioc_table[] = {
    { AX_TCGETS, IOC_OUT, 36 },    { AX_TCSETS, IOC_IN, 36 },     { AX_TCSETSW, IOC_IN, 36 }, { AX_TCSETSF, IOC_IN, 36 },
    { AX_TIOCGWINSZ, IOC_OUT, 8 }, { AX_TIOCSWINSZ, IOC_IN, 8 },
    { AX_TIOCGPGRP, IOC_OUT, 4 },  { AX_TIOCSPGRP, IOC_IN, 4 },   { AX_TIOCGSID, IOC_OUT, 4 },
    { AX_TIOCOUTQ, IOC_OUT, 4 },   { AX_FIONREAD, IOC_OUT, 4 },   { AX_FIONBIO, IOC_IN, 4 },
    { AX_TIOCSTI, IOC_IN, 1 },     { AX_TIOCPKT, IOC_IN, 4 },      /* TIOCSTI: pointer to one char; TIOCPKT: pointer to int (pty master) */
    { AX_TIOCNOTTY, IOC_NOARG, 0 }, { AX_TIOCEXCL, IOC_NOARG, 0 }, { AX_TIOCNXCL, IOC_NOARG, 0 },
    { AX_FIOCLEX, IOC_NOARG, 0 },  { AX_FIONCLEX, IOC_NOARG, 0 },
    /* by value: the integer argument itself is passed, never a pointer */
    { AX_TIOCSCTTY, IOC_BYVAL, 0 }, { AX_TCSBRK, IOC_BYVAL, 0 }, { AX_TCXONC, IOC_BYVAL, 0 },
    { AX_TCFLSH, IOC_BYVAL, 0 },     { AX_TIOCSIG, IOC_BYVAL, 0 },   /* TIOCSIG has _IOW bits but takes its int by value */
};
#define IOC_MAX_STAGE 4096
/* 0 with kind and size set, or -ENOTTY (unknown legacy request), or -EINVAL (staging size too big). */
static int ioc_classify(uint32_t cmd, int *kind, size_t *size)
{
    for (size_t i = 0; i < sizeof ioc_table / sizeof *ioc_table; i++)
        if (ioc_table[i].cmd == cmd) { *kind = ioc_table[i].kind; *size = ioc_table[i].size; return 0; }
    {   /* generic Linux _IOC decode: dir in bits 30..31 (1 = user writes, 2 = user reads), size in bits 16..29 */
        uint32_t dir = cmd >> 30, sz = (cmd >> 16) & 0x3fff;
        if (dir == 0) return -AX_ENOTTY;                 /* unknown legacy request */
        if (sz > IOC_MAX_STAGE) return -AX_EINVAL;
        *size = sz;
        *kind = sz == 0 ? IOC_NOARG : dir == 1 ? IOC_IN : dir == 2 ? IOC_OUT : IOC_INOUT;
        return 0;
    }
}

ax_sysret_t ax_do_ioctl(const ax_syscall_frame_t *f)
{
    int64_t fd = (int64_t)f->arg[0], r;
    uint64_t cmd = f->arg[1] & 0xFFFFFFFFu, uarg = f->arg[2];
    int console = OPS && OPS->console_write && fd >= 0 && fd <= 2 && !OPS->fds_bound;
    int kind = IOC_NOARG;
    size_t size = 0;
    uint64_t kb[IOC_MAX_STAGE / 8];                      /* 8-byte aligned staging buffer */
    if (f->arg[0] > 0x7fffffffu) return AX_ERR(AX_EBADF);   /* fd -1 or above INT_MAX: EBADF before any lookup, as Linux */
    if (console && cmd == AX_TCGETS) {
        uint8_t t[36];
        default_termios(t);
        return ax_copy_to_user(uarg, t, sizeof t) < 0 ? AX_ERR(AX_EFAULT) : 0;
    }
    if (console && cmd == AX_TIOCGWINSZ) {
        uint16_t rows = 25, cols = 80, ws[4] = { 0, 0, 0, 0 };
        if (OPS->console_winsize) (void)OPS->console_winsize(&rows, &cols);
        ws[0] = rows; ws[1] = cols;
        return ax_copy_to_user(uarg, ws, sizeof ws) < 0 ? AX_ERR(AX_EFAULT) : 0;
    }
    if (!OPS || !OPS->ioctl) {
        if (OPS && OPS->fds_bound) return ENOSYS_R;
        return console ? AX_ERR(AX_ENOTTY) : AX_ERR(AX_EBADF);   /* no fd table: fd 3.. is not open (as read/write/lseek) */
    }
    r = ioc_classify((uint32_t)cmd, &kind, &size);
    if (r < 0) return r;
    if (kind == IOC_NOARG) r = OPS->ioctl(fd, cmd, NULL);
    else if (kind == IOC_BYVAL) r = OPS->ioctl(fd, cmd, (void *)(uintptr_t)uarg);
    else {
        if (uarg == 0 || !ax_user_range_ok(uarg, size)) return AX_ERR(AX_EFAULT);
        for (size_t i = 0; i < (size + 7) / 8; i++) kb[i] = 0;
        if ((kind == IOC_IN || kind == IOC_INOUT) && ax_copy_from_user(kb, uarg, size) < 0) return AX_ERR(AX_EFAULT);
        r = OPS->ioctl(fd, cmd, kb);
        if (r >= 0 && (kind == IOC_OUT || kind == IOC_INOUT) && ax_copy_to_user(uarg, kb, size) < 0)
            return AX_ERR(AX_EFAULT);   /* the op already ran; a prefix of the user buffer may have been written */
    }
    return r < -4095 ? AX_ERR(AX_EINVAL) : r;
}

ax_sysret_t ax_do_mprotect(const ax_syscall_frame_t *f)
{
    if (!OPS || !OPS->mprotect) return ENOSYS_R;
    if ((f->arg[0] & 4095) || !ax_user_range_ok(f->arg[0], f->arg[1])) return AX_ERR(AX_EINVAL);
    if (f->arg[1] == 0) return 0;
    return OPS->mprotect(f->arg[0], f->arg[1], f->arg[2]);
}

ax_sysret_t ax_do_munmap(const ax_syscall_frame_t *f)
{
    if (!OPS || !OPS->munmap) return ENOSYS_R;
    if ((f->arg[0] & 4095) || f->arg[1] == 0 || !ax_user_range_ok(f->arg[0], f->arg[1])) return AX_ERR(AX_EINVAL);
    return OPS->munmap(f->arg[0], f->arg[1]);
}

ax_sysret_t ax_do_arch_prctl(const ax_syscall_frame_t *f)
{
    uint64_t code = f->arg[0], a = f->arg[1];
    if (code == AX_ARCH_SET_FS) {
        if (!OPS || !OPS->set_fs_base) return ENOSYS_R;
        if (a >= AX_USER_TOP) return AX_ERR(AX_EPERM); /* non-canonical/kernel base, as Linux */
        return OPS->set_fs_base(a) < 0 ? AX_ERR(AX_EINVAL) : 0;
    }
    if (code == AX_ARCH_GET_FS) {
        uint64_t b;
        if (!OPS || !OPS->get_fs_base) return ENOSYS_R;
        b = OPS->get_fs_base();
        return ax_copy_to_user(a, &b, sizeof b) < 0 ? AX_ERR(AX_EFAULT) : 0;
    }
    return AX_ERR(AX_EINVAL); /* GS and others not supported */
}

ax_sysret_t ax_do_set_tid_address(const ax_syscall_frame_t *f)
{
    if (!OPS || !OPS->set_tid_address) return ENOSYS_R;
    if (f->arg[0] && !ax_user_range_ok(f->arg[0], 4)) return AX_ERR(AX_EFAULT);
    return OPS->set_tid_address(f->arg[0]);
}

#define AX_GETRANDOM_CHUNK 256   /* == AX_RNG_GETRANDOM_MAX of L16's <ax/random.h>: the backend accepts at most this per call */
ax_sysret_t ax_do_getrandom(const ax_syscall_frame_t *f)
{
    uint64_t ubuf = f->arg[0], n = f->arg[1];
    uint32_t fl = (uint32_t)f->arg[2];   /* Linux: unsigned int flags, the upper 32 bits of the register are ignored */
    char kbuf[AX_GETRANDOM_CHUNK];
    int64_t total = 0;
    if (!OPS || !OPS->random_fill) return ENOSYS_R;
    if (fl & ~(uint64_t)(AX_GRND_NONBLOCK | AX_GRND_RANDOM | AX_GRND_INSECURE)) return AX_ERR(AX_EINVAL);
    if ((fl & (AX_GRND_RANDOM | AX_GRND_INSECURE)) == (AX_GRND_RANDOM | AX_GRND_INSECURE)) return AX_ERR(AX_EINVAL); /* mutually exclusive, as Linux */
    if (!ax_user_range_ok(ubuf, n)) return AX_ERR(AX_EFAULT);
    if (n > 33554431) n = 33554431; /* Linux caps one call */
    while (n) {
        size_t c = n > sizeof kbuf ? sizeof kbuf : (size_t)n;
        long r = OPS->random_fill(kbuf, c, fl);
        if (r < 0) return total ? total : (int64_t)r;          /* e.g. -EAGAIN: unseeded and not INSECURE */
        if ((size_t)r != c) return total ? total : AX_ERR(AX_EINVAL);   /* contract: exactly c bytes; anything else is a backend bug */
        if (ax_copy_to_user(ubuf, kbuf, c) < 0) return total ? total : AX_ERR(AX_EFAULT);
        total += (int64_t)c; ubuf += c; n -= c;
    }
    return total;
}

ax_sysret_t ax_do_readlinkat(const ax_syscall_frame_t *f)
{
    char kpath[AX_PATH_MAX], kbuf[AX_PATH_MAX];
    int64_t n, r, dirfd = (int64_t)(int32_t)f->arg[0];
    uint64_t bufsiz = f->arg[3];
    if (!OPS || !OPS->readlinkat) return ENOSYS_R;
    if ((int64_t)bufsiz <= 0) return AX_ERR(AX_EINVAL);
    if (bufsiz > sizeof kbuf) bufsiz = sizeof kbuf;
    if (!ax_user_range_ok(f->arg[2], bufsiz)) return AX_ERR(AX_EFAULT);
    n = ax_strncpy_from_user(kpath, f->arg[1], sizeof kpath);
    if (n < 0) return n;
    if (n == 0) return AX_ERR(AX_ENOENT);
    r = OPS->readlinkat(dirfd, kpath, kbuf, (size_t)bufsiz);
    if (r < 0) return r;
    if (r > (int64_t)bufsiz) r = (int64_t)bufsiz;
    return ax_copy_to_user(f->arg[2], kbuf, (size_t)r) < 0 ? AX_ERR(AX_EFAULT) : r;
}

static void put(char *dst, const char *src)
{
    size_t i = 0;
    for (; src[i] && i < 64; i++) dst[i] = src[i];
}

ax_sysret_t ax_do_uname(const ax_syscall_frame_t *f)
{
    char u[6 * 65];
    for (size_t i = 0; i < sizeof u; i++) u[i] = 0;
    put(u + 0 * 65, "Axiovarn");
    put(u + 1 * 65, "axiovarn");   /* nodename: no hostname store yet */
    put(u + 2 * 65, AX_UNAME_RELEASE);
    put(u + 3 * 65, AX_UNAME_VERSION);
    put(u + 4 * 65, "x86_64");
    /* domainname left empty */
    return ax_copy_to_user(f->arg[0], u, sizeof u) < 0 ? AX_ERR(AX_EFAULT) : 0;
}

/* STUBS: there is no signal delivery yet. They validate arguments and accept,
 * so musl and dash start, but a handler installed here will never run. */
/* result helpers shared by the process-group, kill and signal handlers */
static int64_t id_arg(uint64_t a) { return (int64_t)(int32_t)a; }   /* pid_t is a C int: the low 32 bits count (PROBED) */
static ax_sysret_t ret_id(int64_t r) { return r < -(int64_t)AX_MAX_ERRNO ? AX_ERR(AX_EINVAL) : r; }     /* id >= 0 or -errno */
static ax_sysret_t ret_zero(int64_t r) { return (r > 0 || r < -(int64_t)AX_MAX_ERRNO) ? AX_ERR(AX_EINVAL) : r; }   /* 0 or -errno */

ax_sysret_t ax_do_rt_sigaction(const ax_syscall_frame_t *f)
{
    /* sig is a C int in Linux: the low 32 bits count (PROBED on Linux 7.2.15: 2^32|10 is SIGUSR1, 2^32|0 is EINVAL) */
    int64_t sig = (int32_t)f->arg[0];
    uint64_t act = f->arg[1], old = f->arg[2], ss = f->arg[3];
    if (ss != 8) return AX_ERR(AX_EINVAL);
    if (sig < 1 || sig > 64 || ((sig == 9 || sig == 19) && act)) return AX_ERR(AX_EINVAL);
    if (OPS && OPS->rt_sigaction) {   /* backend present: it replaces the accept-and-ignore code below completely */
        uint64_t knew[4], kold[4];
        if (act && ax_copy_from_user(knew, act, sizeof knew) < 0) return AX_ERR(AX_EFAULT);
        for (int i = 0; i < 4; i++) kold[i] = 0;
        int64_t r = ret_zero(OPS->rt_sigaction(sig, act ? (const struct ax_proc_sigact *)knew : NULL,
                                                old ? (struct ax_proc_sigact *)kold : NULL, 8));
        if (r < 0) return r;   /* the old action is NOT copied out on failure */
        if (old && ax_copy_to_user(old, kold, sizeof kold) < 0) return AX_ERR(AX_EFAULT);   /* not rolled back (BELIEVED as Linux) */
        return 0;
    }
    if (act) {   /* really read it: an unmapped pointer is EFAULT (PROBED), a range check alone would accept it */
        char knew[32];
        if (ax_copy_from_user(knew, act, sizeof knew) < 0) return AX_ERR(AX_EFAULT);
    }
    if (old) {
        char z[32]; for (size_t i = 0; i < sizeof z; i++) z[i] = 0;
        if (ax_copy_to_user(old, z, sizeof z) < 0) return AX_ERR(AX_EFAULT);
    }
    return 0;
}

ax_sysret_t ax_do_rt_sigprocmask(const ax_syscall_frame_t *f)
{
    int32_t how = (int32_t)f->arg[0];   /* C int in Linux: low 32 bits (PROBED: 2^32|SIG_SETMASK is valid) */
    uint64_t set = f->arg[1], old = f->arg[2], ss = f->arg[3];
    if (ss != 8) return AX_ERR(AX_EINVAL);                       /* checked first, even with NULL pointers (PROBED) */
    if (set && (how < 0 || how > 2)) return AX_ERR(AX_EINVAL);   /* how is only checked with a set (PROBED) */
    if (OPS && OPS->rt_sigprocmask) {   /* backend present: it replaces the accept-and-ignore code below completely */
        uint64_t kset = 0, kold = 0;
        if (set && ax_copy_from_user(&kset, set, sizeof kset) < 0) return AX_ERR(AX_EFAULT);
        int64_t r = ret_zero(OPS->rt_sigprocmask(how, set ? &kset : NULL, old ? &kold : NULL, 8));
        if (r < 0) return r;
        if (old && ax_copy_to_user(old, &kold, sizeof kold) < 0) return AX_ERR(AX_EFAULT);
        return 0;
    }
    if (set) {
        uint64_t knew;
        if (ax_copy_from_user(&knew, set, sizeof knew) < 0) return AX_ERR(AX_EFAULT);
    }
    if (old) {
        uint64_t z = 0;
        if (ax_copy_to_user(old, &z, sizeof z) < 0) return AX_ERR(AX_EFAULT);
    }
    return 0;
}

/* ---- process groups and sessions (c3) ---- */

ax_sysret_t ax_do_setpgid(const ax_syscall_frame_t *f)
{
    int64_t pid = id_arg(f->arg[0]), pgid = id_arg(f->arg[1]);
    if (!OPS || !OPS->setpgid) return ENOSYS_R;
    if (pid < 0 || pgid < 0) return AX_ERR(AX_EINVAL);
    return ret_zero(OPS->setpgid(pid, pgid));
}
ax_sysret_t ax_do_getpgid(const ax_syscall_frame_t *f)
{
    int64_t pid = id_arg(f->arg[0]);
    if (!OPS || !OPS->getpgid) return ENOSYS_R;
    if (pid < 0) return AX_ERR(AX_ESRCH);
    return ret_id(OPS->getpgid(pid));
}
ax_sysret_t ax_do_getpgrp(const ax_syscall_frame_t *f)
{
    (void)f;
    return (OPS && OPS->getpgrp) ? ret_id(OPS->getpgrp()) : ENOSYS_R;
}
ax_sysret_t ax_do_setsid(const ax_syscall_frame_t *f)
{
    (void)f;
    return (OPS && OPS->setsid) ? ret_id(OPS->setsid()) : ENOSYS_R;
}
ax_sysret_t ax_do_getsid(const ax_syscall_frame_t *f)
{
    int64_t pid = id_arg(f->arg[0]);
    if (!OPS || !OPS->getsid) return ENOSYS_R;
    if (pid < 0) return AX_ERR(AX_ESRCH);
    return ret_id(OPS->getsid(pid));
}

/* ---- kill / tkill / tgkill (c4) ---- */
#define SIG_OK(sig) ((sig) >= 0 && (sig) <= 64)   /* PROBED: -1 and 65 are EINVAL, 0 is the existence probe */
ax_sysret_t ax_do_kill(const ax_syscall_frame_t *f)
{
    int64_t pid = id_arg(f->arg[0]), sig = id_arg(f->arg[1]);
    if (!OPS || !OPS->kill) return ENOSYS_R;
    if (!SIG_OK(sig)) return AX_ERR(AX_EINVAL);
    if (pid == (int64_t)INT32_MIN) return AX_ERR(AX_ESRCH);   /* PROBED; keeps the backend from negating INT_MIN */
    return ret_zero(OPS->kill(pid, sig));
}
ax_sysret_t ax_do_tkill(const ax_syscall_frame_t *f)
{
    int64_t tid = id_arg(f->arg[0]), sig = id_arg(f->arg[1]);
    if (!OPS || !OPS->tkill) return ENOSYS_R;
    if (tid <= 0 || !SIG_OK(sig)) return AX_ERR(AX_EINVAL);
    return ret_zero(OPS->tkill(tid, sig));
}
ax_sysret_t ax_do_tgkill(const ax_syscall_frame_t *f)
{
    int64_t tgid = id_arg(f->arg[0]), tid = id_arg(f->arg[1]), sig = id_arg(f->arg[2]);
    if (!OPS || !OPS->tgkill) return ENOSYS_R;
    if (tgid <= 0 || tid <= 0 || !SIG_OK(sig)) return AX_ERR(AX_EINVAL);
    return ret_zero(OPS->tgkill(tgid, tid, sig));
}

ax_sysret_t ax_do_rt_sigsuspend(const ax_syscall_frame_t *f)
{
    uint64_t kmask;
    if (!OPS || !OPS->rt_sigsuspend) return ENOSYS_R;
    if (f->arg[1] != 8) return AX_ERR(AX_EINVAL);                                   /* first, PROBED */
    if (ax_copy_from_user(&kmask, f->arg[0], sizeof kmask) < 0) return AX_ERR(AX_EFAULT);   /* before the backend: it never sees NULL */
    return ret_zero(OPS->rt_sigsuspend(&kmask, 8));   /* -EINTR normally; -514 becomes -EINTR in the final guard (TEMPORARY) */
}

#define REG(nr, fn, nm, na, fl) do { \
    ax_syscall_entry_t e_ = { fn, nm, na, fl }; (void)ax_syscall_register(nr, &e_); } while (0)

void ax_syscall_init(const ax_syscall_ops_t *ops)
{
    extern const ax_syscall_ops_t *ax_ops;
    ax_ops = ops;
    REG(AX_SYS_read, ax_do_read, "read", 3, 0);
    REG(AX_SYS_write, ax_do_write, "write", 3, 0);
    REG(AX_SYS_open, ax_do_open, "open", 3, 0);
    REG(AX_SYS_close, ax_do_close, "close", 1, 0);
    REG(AX_SYS_mmap, ax_do_mmap, "mmap", 6, 0);
    REG(AX_SYS_brk, ax_do_brk, "brk", 1, 0);
    REG(AX_SYS_getpid, ax_do_getpid, "getpid", 0, 0);
    REG(AX_SYS_clone, ax_do_clone, "clone", 5, 0);
    REG(AX_SYS_fork, ax_do_fork, "fork", 0, 0);
    REG(AX_SYS_execve, ax_do_execve, "execve", 3, 0);
    REG(AX_SYS_exit, ax_do_exit, "exit", 1, AX_SCF_NORETURN);
    REG(AX_SYS_wait4, ax_do_wait4, "wait4", 4, 0);
    REG(AX_SYS_exit_group, ax_do_exit_group, "exit_group", 1, AX_SCF_NORETURN);
    {   /* native range: not part of AX_LINUX_SYSCALLS */
        ax_syscall_entry_t e_ = { ax_do_procinfo, "ax_procinfo", 4, AX_SCF_NATIVE };
        (void)ax_syscall_register(AX_SYS_NATIVE_FIRST, &e_);
    }
    REG(AX_SYS_pipe, ax_do_pipe, "pipe", 1, 0);
    REG(AX_SYS_pipe2, ax_do_pipe2, "pipe2", 2, 0);
    REG(AX_SYS_dup3, ax_do_dup3, "dup3", 3, 0);
    REG(AX_SYS_reboot, ax_do_reboot, "reboot", 4, AX_SCF_NORETURN);
    REG(AX_SYS_lseek, ax_do_lseek, "lseek", 3, 0);
    REG(AX_SYS_getdents64, ax_do_getdents64, "getdents64", 3, 0);
    REG(AX_SYS_mkdir, ax_do_mkdir, "mkdir", 2, 0);
    REG(AX_SYS_fcntl, ax_do_fcntl, "fcntl", 3, 0);
    REG(AX_SYS_getuid, ax_do_getuid, "getuid", 0, 0);
    REG(AX_SYS_geteuid, ax_do_geteuid, "geteuid", 0, 0);
    REG(AX_SYS_getgid, ax_do_getgid, "getgid", 0, 0);
    REG(AX_SYS_getegid, ax_do_getegid, "getegid", 0, 0);
    REG(AX_SYS_umask, ax_do_umask, "umask", 1, 0);
    REG(AX_SYS_setuid, ax_do_setuid, "setuid", 1, 0);
    REG(AX_SYS_setgid, ax_do_setgid, "setgid", 1, 0);
    REG(AX_SYS_stat, ax_do_stat, "stat", 2, 0);
    REG(AX_SYS_lstat, ax_do_lstat, "lstat", 2, 0);
    REG(AX_SYS_newfstatat, ax_do_newfstatat, "newfstatat", 4, 0);
    REG(AX_SYS_getcwd, ax_do_getcwd, "getcwd", 2, 0);
    REG(AX_SYS_chdir, ax_do_chdir, "chdir", 1, 0);
    REG(AX_SYS_vfork, ax_do_vfork, "vfork", 0, 0);
    REG(AX_SYS_writev, ax_do_writev, "writev", 3, 0);
    REG(AX_SYS_unlink, ax_do_unlink, "unlink", 1, 0);
    REG(AX_SYS_getppid, ax_do_getppid, "getppid", 0, 0);
    REG(AX_SYS_setpgid, ax_do_setpgid, "setpgid", 2, 0);
    REG(AX_SYS_getpgid, ax_do_getpgid, "getpgid", 1, 0);
    REG(AX_SYS_getpgrp, ax_do_getpgrp, "getpgrp", 0, 0);
    REG(AX_SYS_setsid, ax_do_setsid, "setsid", 0, 0);
    REG(AX_SYS_getsid, ax_do_getsid, "getsid", 1, 0);
    REG(AX_SYS_kill, ax_do_kill, "kill", 2, 0);
    REG(AX_SYS_tkill, ax_do_tkill, "tkill", 2, 0);
    REG(AX_SYS_tgkill, ax_do_tgkill, "tgkill", 3, 0);
    REG(AX_SYS_rt_sigsuspend, ax_do_rt_sigsuspend, "rt_sigsuspend", 2, 0);
    REG(AX_SYS_dup, ax_do_dup, "dup", 1, 0);
    REG(AX_SYS_dup2, ax_do_dup2, "dup2", 2, 0);
    REG(AX_SYS_openat, ax_do_openat, "openat", 4, 0);
    REG(AX_SYS_fstat, ax_do_fstat, "fstat", 2, 0);
    REG(AX_SYS_ioctl, ax_do_ioctl, "ioctl", 3, 0);
    REG(AX_SYS_mprotect, ax_do_mprotect, "mprotect", 3, 0);
    REG(AX_SYS_munmap, ax_do_munmap, "munmap", 2, 0);
    REG(AX_SYS_arch_prctl, ax_do_arch_prctl, "arch_prctl", 2, 0);
    REG(AX_SYS_set_tid_address, ax_do_set_tid_address, "set_tid_address", 1, 0);
    REG(AX_SYS_getrandom, ax_do_getrandom, "getrandom", 3, 0);
    REG(AX_SYS_readlinkat, ax_do_readlinkat, "readlinkat", 4, 0);
    REG(AX_SYS_uname, ax_do_uname, "uname", 1, 0);
    REG(AX_SYS_rt_sigaction, ax_do_rt_sigaction, "rt_sigaction", 4, 0);
    REG(AX_SYS_rt_sigprocmask, ax_do_rt_sigprocmask, "rt_sigprocmask", 4, 0);
}
