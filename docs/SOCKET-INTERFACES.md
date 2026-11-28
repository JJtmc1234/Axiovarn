<!-- SPDX-License-Identifier: MIT -->
# Socket layer: interface survey of main (T033 stage 1)

Author: L10-W03. Read only survey, no code changed. Input for W01's docs/SOCKET-DESIGN.md.

**Base:** surveyed at main `cc7178f8`, then re-checked at main `a1851973`. Every file cited below is byte-identical between the two commits (`git diff --quiet cc7178f8 a1851973 -- <file>` for each cited file), so all `file:line` numbers hold on `a1851973`. The `[NOT FOUND]` claims (no `kernel/proc/`, no `ax/proc.h`, no `ax/waitq.h`, no SIGPIPE code, no `ax_fd_install`, no socket syscall numbers) were re-searched on `a1851973` and still hold.
**Labels:** `[SR]` = SOURCE-READING, I read that file at that line. `[PROPOSAL]` = my suggestion, not in the code. `[NOT FOUND]` = I searched and there is nothing. The Linux syscall numbers in 5.3 are checked against the host header `/usr/include/asm/unistd_64.h` and marked `[HOST-TOOL]`.

## 0. Summary of answers

**(a) Does S_IFSOCK + a sockfs fit as an `ax_fs_ops` provider without VFS changes?**
Mostly yes for the *object*: a sockfs can be copied from pipefs (internal superblock, one inode per socket, anonymous dentry, `ax_fd_open`). It does NOT fit for three things:
1. Anything beyond read/write (addresses, flags, ancillary data, accept, connect) has no `ax_fs_ops` slot, so it needs sockfs-specific entry points called from the syscall layer, like `ax_pipefs_pipe2`. [PROPOSAL]
2. In-flight file references (SCM_RIGHTS) need an API vfs.h does not have (section 2.3). That is a real VFS change, additive.
3. poll/select readiness has no op and no handler (section 2.5).

**(b) What MUST change** in vfs.h and the syscall layer: section 5.

**(c) Test patterns** (host and QEMU ring 3): section 6.

## 1. Claims from L05/L07 that I checked

| # | Claim | Verdict | Evidence |
|---|---|---|---|
| 1 | `ax_fd_get` returns a borrowed `ax_file*`, no refcount | TRUE | `kernel/fs/vfs/fd.c:23`: plain slot read, no `refcount++`. Declared `vfs.h:458` "borrowed pointer". |
| 2 | No public `ax_file_get/put` or install-existing-file API in vfs.h | TRUE | `[NOT FOUND]` in vfs.h (whole file read, 520 lines). `file_put_` is `static` (`fd.c:5-8`). The refcount is bumped inline in `ax_fdtable_clone` (`fd.c:31`), `ax_fd_dup` (`fd.c:68`) and `ax_fd_dup2` (`fd.c:74`). The only way to create an `ax_file` is `ax_fd_open` (`fd.c:36-60`), which allocates a new one. |
| 3 | `ax_file_hooks.close(ctx, owner, f, last)` runs per descriptor close before the release; inode `ops->release` runs at inode refcount zero | TRUE, with a nuance | Hook: `vfs.h:416-420`; `close_slot_` in `fd.c:10-14` calls the hook, then `file_put_`. `last` is `f->refcount==1`. Inode release: `vfs.h:12-15`, `150-153`. Nuance: the file's dentry holds the inode, and `file_put_` only drops the dentry (`fd.c:7`), so `release` runs when the last dentry/inode reference goes, which is not necessarily inside `close()`. The "last close" of a socket is what the hook's `last==1` reports, or `release` once nothing else holds the inode. I did not read `inode.c`/`dentry.c`, so the exact moment of `release` after the last `ax_dentry_put` is from the header comments only. |
| 4 | Hooks are one global set owned by the process layer | HALF WRONG | One global set: TRUE, `fd.c:4` (`static ax_file_hooks hooks_`) and `fd.c:15` (setting replaces it, NULL clears). "Owned by the process layer": WRONG on main. The only caller of `ax_vfs_set_file_hooks` outside tests is the **lock manager**, `kernel/fs/lock/lock_vfs.c:27-31` (L07), which uninstalls with NULL at `lock_vfs.c:33-36`. Consequence: if sockfs or the process layer also installs a hook it replaces the lock manager's. A sockfs must not depend on this hook. Use inode `release`, or ask L07 for a hook chain. |
| 5 | ops slots live in syscall_dispatch.h from "about line 241"; a NULL slot gives -ENOSYS | PARTLY | The struct `ax_syscall_ops` starts at `syscall_dispatch.h:145` and ends at `:282`. Lines 236-282 hold pgid/signal/pipe2/dup3/procinfo/readlinkat. NULL gives -ENOSYS for most slots (pipe2 `handlers.c:87`, tgkill `:737`), but not all: dup3 NULL falls back to dup2 (`syscall_dispatch.h:275-277`, `handlers.c:108-109`), rt_sigaction/rt_sigprocmask NULL use accept-and-ignore stubs (`:254-256`), and read/write with NULL `fd_read`/`fd_write` give -EBADF while `fds_bound==0` (`handlers.c:16`, `:24`). |
| 6 | ops_wire.c is excluded from the default image unless AX_PROC_ENABLE=1 (kernel/proc/Makefile.inc) | CANNOT VERIFY, evidence points to "not on main" | At `cc7178f8` there is no `kernel/proc/` directory and no `ax/proc.h` (`git ls-tree`). `AX_PROC_ENABLE` does not occur in any Makefile or .inc on main. `kernel/syscall/ops_wire.c:11-13` guards its whole body with `__has_include(<ax/proc.h>)`, so on main it compiles to an empty file. On main `a1851973` `kernel/proc/Makefile.inc` also does not exist; `AX_PROC_ENABLE` appears only in `docs/SCHED-STATUS.md:91,102`, which says the flag-on link "still fails at axfs/perm.h". So the flag lives on an unmerged branch. |
| 7 | waitq API in `kernel/include/ax/waitq.h` (`ax_waitq_wait_ex`, INTR/FATAL flags); `wait_bind.c` implements axfs/wait.h | HALF WRONG | `kernel/include/ax/waitq.h` does not exist. The API is in `kernel/include/ax/preempt.h` (`ax_waitq_wait_ex` at `:177`, flags described at `:75`). `kernel/sched/wait_bind.c` implementing `axfs/wait.h`: TRUE, `wait_bind.c:31-46` (`ax_wait_until`, `ax_wait_until_ms`, `ax_wake`). It uses `ax_waitq_wait_cond_ex(..., AX_WAITF_INTR, 0)` (`:33`), hashes channels onto 64 queues (`:20-29`) and maps any negative result to -AX_EINTR. I only confirmed the INTR flag name, not a FATAL flag. |
| 8 | Dispatcher final guard maps -512/-513/-514/-516 to -EINTR | TRUE | `kernel/syscall/dispatch.c:55-65` (restart codes at `:57-59`), documented in `docs/SYSCALL-KERNEL.md:372,377`. It is marked TEMPORARY. Other values in [-4095,-512] become -EINVAL (`dispatch.c:62`). |
| 9 | No signal delivery on main | TRUE | `docs/SYSCALL-KERNEL.md:87` ("No signal is ever delivered or blocked"), `:377` (TODO for the delivery hook). `kill`/`tkill`/`tgkill` only forward to ops slots (`handlers.c:735-740, 804-806`), and those slots are NULL on main, so they return -ENOSYS. |

## 2. VFS, file and fd interfaces (`kernel/fs/include/axfs/vfs.h`, `kernel/fs/vfs/fd.c`)

### 2.1 Inode and file objects
- `struct ax_inode` (`vfs.h:234-246`): `sb`, `ino`, `mode`, `nlink`, `refcount`, `priv`, `rdev`. Create with `ax_inode_new(sb, ino, mode)` (`:249`), which returns one reference. `ax_inode_get`/`ax_inode_put` at `:250-251`; at zero the VFS calls `ops->release` and then frees the inode (`:13-15`).
- `struct ax_file` (`vfs.h:395-400`): `dentry`, `offset`, `flags`, `refcount`. An open file **always has a dentry**; there is no file-without-dentry. `file_put_` drops the dentry when the count hits zero (`fd.c:7`).
- `ax_fdtable` (`vfs.h:402-406`): `slot[256]` (`AX_FD_MAX`, `:53`), `cloexec[256]`, `owner`. `ax_fdtable_clone` shares `ax_file` objects (`fd.c:29-33`).
- `ax_fs_ops` (`vfs.h:118-190`) has: mount, unmount, sync, lookup, read, write, readdir, create, mkdir, unlink, rmdir, rename, symlink, readlink, truncate, stat, release, link, setattr, open, setflags, mknod, revalidate, ioctl. `read`/`write` take `(inode, off, buf, n)`: **no `ax_file`, no per-call flags, no address, no ancillary data**. `ioctl` is the only op that gets the `ax_file` (`:189`).

### 2.2 How a non-path object becomes an fd (the pipefs model)
- Internal superblock never mounted: `pipefs.c:207-221` (static `anon_fs`, `anon_sb`, filled lazily; `dev` made unique at `:218`). The type is registered separately (`pipefs_type`, `:585-594`).
- Create the inodes, wrap each in an anonymous dentry (`ax_dentry_new(NULL, "", inode)`, `pipefs.c:231-232`), then `ax_fd_open(t, dentry, flags)` (`:238-239`), then drop the temporary dentry reference (`:240-241`). `ax_fd_open` (`fd.c:36-60`) accepts any non-directory inode, checks access mode and read-only superblock (`:39-42`), picks the lowest free fd (`:43`, -EMFILE when full), and applies `AX_O_CLOEXEC` to `cloexec[fd]` (`:59`). It strips CLOEXEC/CREAT/EXCL/TRUNC from `f->flags` (`:58`).
- Failure unwind: close the first fd if the second open fails (`pipefs.c:243-246`). CLOEXEC for pipe2 is applied after both opens (`:247-250`).
- Alternative for objects reached from a path: `ops->open` may return a replacement inode in `*replace`; the VFS then makes an anonymous dentry and counts it in `sb->anon_dentries` (`vfs.h:162-168`, `fd.c:45-54`). Anonymous dentries pin the mount (`vfs.h:231,272,320-323`), which matters only for mounted filesystems, not for an internal superblock.
- pipe end inodes: `end_new` (`pipefs.c:131-158`), mode `AX_S_IFIFO|0400/0200`, state in `inode->priv` (`pend`), shared buffer `pipe_t` with its own refcount `refs` (`:102-108`). `end_release` (`:160-175`) decrements readers/writers and wakes the other side: readers see EOF, writers see EPIPE.
- Blocking and non-blocking: `e_read`/`e_write` (`pipefs.c:263-313`). The non-block flag lives **in the inode** (`pend.nonblock`, set at creation `:139`, changed by `setflags` -> `pipefs_set_nonblock`, `:256-261`, `:573-577`), because `ops->read` never sees the file's flags. `ax_fd_set_flags` calls `ops->setflags` before storing the new flags (`fd.c:153-162`).
- Close behavior: closing the last descriptor of a pipe end drops file -> dentry -> inode refs, and inode `release` runs `end_release`. So "peer closed" detection works through inode release, not through the file hooks.
- Wait pattern: a `cond` callback plus a channel address: `read_ready`/`write_ready`/`open_ready` (`pipefs.c:49-71`) with `ax_wait_until(&p->rchan, read_ready, p)` (`:280`). Always loop and re-check, wakeups can be spurious (`wait.h:11-12`). Producers change state first, then `ax_wake` (`:275,304`).
- EPIPE: `e_write` returns `-AX_EPIPE` when there are no readers and nothing was written (`pipefs.c:297`), or the partial count if some bytes went in. Partial results are returned as a short count (`:296-311`).

### 2.3 In-flight file references (SCM_RIGHTS)  `[NOT FOUND]`
vfs.h has no way to hold an `ax_file` outside an fd table and install it later. What exists:
- Take a ref: only by inline `f->refcount++` inside fd.c (`:31,68,74`). Not public.
- Drop a ref: `file_put_`, `static` (`fd.c:5`). Dropping through `ax_fd_close` needs the file to be in a slot.
- Install into a slot: `ax_fd_open` (new file from a dentry) and `ax_fd_dup`/`dup2` (same table). No "put this `ax_file*` at the lowest free fd with CLOEXEC".
- `ax_fd_get` is borrowed (`fd.c:23`), so a sender can read the pointer but must add a reference itself.
- CLOEXEC on install: `ax_fd_open` sets it from the open flags (`fd.c:59`); `ax_fd_set_cloexec` sets it afterwards (`fd.c:124-128`). `ax_fd_dup` clears it (`:68`). Linux's `MSG_CMSG_CLOEXEC` would be `ax_fd_set_cloexec` after an install call.
- Hook interaction: a file that is only in flight is in no table, so the `close` hook never sees it. Dropping an in-flight file with the future public `put` would not call `hooks_.close`. For the lock manager (flock/POSIX locks, `lock_vfs.c:22-25`) this matters: a lock held through a descriptor that only lives in a message is not released until the last reference is gone. [PROPOSAL: decide this on purpose in the design.]

[PROPOSAL] smallest additive API in vfs.h: `ax_file *ax_file_get(ax_file *f)`, `void ax_file_put(ax_file *f)` (runs the same close hook with `last` computed, owner 0), `int ax_fd_install(ax_fdtable *t, ax_file *f, int cloexec)` (takes its own reference, returns the fd or -EMFILE). vfs.h states additive changes are allowed after siblings code to it, with a note to L07 (`vfs.h:20-21`, version `AX_VFS_API_VERSION 1` at `:38`).

### 2.4 Locking
There is **no fd-table lock and no file or inode lock today**. `vfs.h:16-17`: "No locking yet (single threaded host tests)". The LOCKING PLAN (`vfs.h:460-515`) is a design note, explicitly "NOT implemented" (`:461`); it plans `fdtable->lock` (spin) and `file->lock` (mutex) (`:484-488`). `fd.c` contains no lock calls. `ax_wait_until`'s `cond` runs with IRQs off (`wait.h:9-11`), so on a single CPU the IRQ-off window is the only atomicity there is (`wait_bind.c:2-3`). A sockfs written now is therefore single-CPU correct only.

### 2.5 Things the VFS does not have that sockets need
- No `poll` op in `ax_fs_ops` (`vfs.h:118-190`). `poll` (7) and `select` (23) are in the number table (`syscall.h:34,50`) but have **no `REG`** in `handlers.c` (REG list `:758-822`), so they return -ENOSYS. A server using poll/select/epoll cannot run until a readiness mechanism exists. [PROPOSAL: additive `int (*poll)(ax_inode*, ax_file*, uint32_t events, void **chan)` or a sockfs-only readiness call.]
- fstat works: `ax_fd_fstat` goes to `ops->stat`; set `st_mode = AX_S_IFSOCK|0777` there. `AX_S_IFSOCK` (`abi_types.h:181`), `AX_S_ISSOCK` (`:209`), `AX_DT_SOCK` (`:560`) exist.
- `ax_vfs_mknod` accepts `AX_S_IFSOCK` (`kernel/fs/vfs/ops.c:151`, doc at `vfs.h:363-368`) and tmpfs's `tmpfs_mknod` allows it (`kernel/fs/tmpfs/tmpfs.c:319-324`). So the *filesystem node* an AF_UNIX `bind()` creates already works. What is missing is the link from that node back to the listening socket object (see 5.1).

## 3. Blocking, wait and interrupts (`axfs/wait.h`, `kernel/sched/wait_bind.c`)
- `ax_wait_until(chan, cond, arg)`: `wait.h:46`, contract `:6-15`. Returns 0 woken or cond true; -AX_EINTR if interrupted. Check-and-sleep is atomic with respect to `ax_wake`.
- `ax_wait_until_ms(chan, cond, arg, ms)`: `wait.h:47`; 1 = cond true, 0 = timeout, -EINTR. Usable for SO_RCVTIMEO/SO_SNDTIMEO and connect timeouts.
- `ax_wake(chan)`: `wait.h:48`; wakes all sleepers on the hashed queue.
- `cond` rules: IRQs off, loads and compares only, no locks, no allocation (`wait.h:9-11`, `:35-39`).
- All waits are interruptible (`wait_bind.c:14`). Interrupt means -AX_EINTR to the caller (`wait_bind.c:34`). The final guard (`dispatch.c:55-65`) is only for restart codes returned by handlers; sockfs should return -AX_EINTR itself. With no signal delivery on main, EINTR can only come from kill/fatal paths in the scheduler, not from handlers running (claim 9).
- Host tests supply their own `ax_wait_until`/`ax_wake` (section 6.2).

## 4. Syscall layer (`kernel/syscall/*`, `kernel/include/ax/syscall*.h`, `abi_types.h`)

### 4.1 Tables and registration
- Number space: Linux table `0..AX_SYS_LINUX_LAST=511`, native `4096..8191` (`syscall.h:19-23`). Two static tables (`dispatch.c:10-11`).
- The Linux names come from `AX_LINUX_SYSCALLS(X)` (`syscall.h:26-135`) as `X(name, number)`. Examples: `X(pipe, 22)` (`:49`), `X(clone, 56)`, `X(dup3, 292)` (`:128`), `X(pipe2, 293)` (`:127`).
- **Verified absent:** none of 41 to 55 and 288 is in the list. The entries between 40 and 56 in the Linux table are only `clone 56` upward; numbers 41-55 and 288 do not appear (searched with a regex over `X(name, N)` for 4x, 5x, 28x, 29x: only 56-59, 292, 293 matched). So `socket`...`getsockopt` and `accept4` are unknown to the dispatcher and return -ENOSYS (`dispatch.c:67-79`, unknown numbers are logged once, `:73-77`).
- Registration: `ax_syscall_register(nr, &entry)` (`dispatch.c:31-40`, -EEXIST if taken, -EINVAL outside the two ranges). Handlers are registered in `ax_syscall_init` with `REG(AX_SYS_x, ax_do_x, "x", nargs, flags)` (`handlers.c:751-752` macro, `:754-822` list). `AX_SYS_<name>` constants are generated from the X table, so the number must be added to `syscall.h` first. Handler prototypes are declared in `syscall_dispatch.h` (`ax_do_pipe2` at `:405`). Handler type: `ax_sysret_t fn(const ax_syscall_frame_t *f)` with `f->arg[0..5]` (`syscall_dispatch.h:68`).
- Handlers do not touch the VFS directly. They validate arguments and call a backend through `ax_syscall_ops_t` (`syscall_dispatch.h:145-282`), set by `ax_syscall_init(ops)`.

### 4.2 How pipe2 is wired (copy this pattern)
1. Number: `X(pipe2, 293)` (`syscall.h:127`).
2. Handler `do_pipe` (`handlers.c:83-98`): ops-NULL check first (`:87`); flag mask check (`:88`, -EINVAL); user range check of the 8-byte result (`:89`, -EFAULT); call the backend with a kernel array (`:90-91`); `ax_copy_to_user` the result (`:93`); if that faults, close both fds via `ops->fd_close` and return -EFAULT (`:94-95`). Registered at `handlers.c:776`.
3. Backend slot: `int64_t (*pipe2)(int kfds[2], uint64_t flags)` (`syscall_dispatch.h:274`); documented at `:269-273`.
4. The VFS side is `ax_pipefs_pipe2(ax_fdtable *t, int kfds[2], unsigned flags)` (`pipefs.c:223-254`, declared `pipefs.h:58`). **Nothing on main connects the two:** `.pipe2 =` is only set in the host test (`tests/host/syscall/syscall_test.c:84`), and `ax_pipefs_pipe2` is only called from `test_pipefs.c`. The adapter that supplies the current process's `ax_fdtable` is W11's, not on main (`docs/SYSCALL-KERNEL.md:192-194`: "no VFS or fd table on main").
5. Table check: `tests/host/syscall/status_table.py --check` runs from `run.sh:46` and **fails** when a handler is registered or removed or the ENOSYS set changes. Registering socket handlers requires regenerating the status table in `docs/SYSCALL-KERNEL.md` (`run.sh:43-44`).

### 4.3 User pointers
- Range predicate: `ax_user_range_valid(p, len)` in `kernel/include/ax/user_range.h:20-26`: valid user range is `[0x10000, 0x7FFFFFFFF000)`; `len==0` is valid for `p <= 0x800000000000`; no wraparound (`len <= MAX - p`). Wrapped as `ax_user_range_ok` (`syscall_dispatch.h:118-121`).
- Copies: `ax_copy_from_user` / `ax_copy_to_user` (`usercopy.c:11-31`) check the range first (-EFAULT), return 0 for `len==0`, then call `ax_ops->arch_copy_*`, which use the fixup mechanism so an in-range but unmapped page returns -EFAULT instead of faulting (`syscall_dispatch.h:123-129`, `ax/fixup.h`). `ax_strncpy_from_user` copies page-bounded chunks (`usercopy.c:35-54`). Never read user memory twice; writev copies each iovec in separately (`handlers.c:57-81`, comment `:57-59`).
- Rule for a user struct containing pointers (msghdr, iovec, sockaddr): copy the struct in once, range-check every inner pointer and length separately, copy payload through a bounded kernel buffer (`AX_IO_CHUNK`, see `write_fd`, `handlers.c:27-50`). iovec limit 1024 (`handlers.c:65`).
- `docs/SYSCALL-KERNEL.md:35`: copy helpers may sleep, do not call with spinlocks held.

### 4.4 EPIPE and SIGPIPE  `[NOT FOUND]`
Nothing turns `-AX_EPIPE` into a signal. Searched all of kernel, tests and docs at `cc7178f8`:
- `AX_SIGPIPE` is defined (`abi_types.h:324`) and used nowhere else.
- `pipefs.h:13` says "the syscall layer turns that into SIGPIPE", but `write_fd` just returns the backend's error (`handlers.c:44`, `return total ? total : w`).
- Delivery itself does not exist (claim 9). The closest hooks are the ops slots `kill`/`tkill`/`tgkill` (`syscall_dispatch.h:251-253`), NULL on main, and the dispatcher has no "current task" signal-raise slot. A handler would have to call `ops->getpid` plus `ops->kill`, or `ops->gettid`-style data that does not exist as an ops slot (`gettid` is in the table at `syscall.h:110` but I did not check for a handler).
- So today `write()` to a pipe with no readers returns -EPIPE and the process keeps running. This is a pre-existing gap for pipes as well as sockets.
[PROPOSAL] sockfs returns -AX_EPIPE; the *handler* for send/sendto/sendmsg/write raises SIGPIPE through a new ops slot (for example `int64_t (*raise_sigpipe)(void)`, NULL = skip) unless MSG_NOSIGNAL, and return -EPIPE either way. Decide with L05 whether the same hook also fixes `write()` on pipes.

### 4.5 Errno and ABI constants
Present: `AX_ENOTSOCK` 88, `AX_EPROTOTYPE` 91, `AX_EPROTONOSUPPORT` 93, `AX_EOPNOTSUPP` 95, `AX_EAFNOSUPPORT` 97, `AX_EADDRINUSE` 98, `AX_EADDRNOTAVAIL` 99, `AX_ECONNRESET` 104, `AX_EISCONN` 106, `AX_ENOTCONN` 107, `AX_ECONNREFUSED` 111 (`syscall.h:370-393`), plus `AX_EPIPE` (`:316`). `AX_O_NONBLOCK`/`AX_O_CLOEXEC` exist (flags used by pipe2).
Absent `[NOT FOUND]` in abi_types.h and syscall.h: `AF_*`, `SOCK_*`, `SOL_*`, `SO_*`, `MSG_*`, `SCM_RIGHTS`, `struct sockaddr`/`sockaddr_un`, `msghdr`, `cmsghdr`, `ucred`. These must be added to `abi_types.h` with layout checks (the header has a layout-check harness, `docs/SYSCALL-ABI.md:103`).

## 5. What must change

### 5.1 Does sockfs fit as an `ax_fs_ops` provider?
Yes for lifetime, naming and fd plumbing (section 2.2). Design points to carry into SOCKET-DESIGN.md:
- sockfs as an internal NODEV filesystem with its own `ax_fs_type` and static superblock, `S_IFSOCK` inodes, `release` does the close work. [PROPOSAL]
- `ops->read`/`ops->write` can implement `read(2)`/`write(2)` on a connected stream socket (no addresses). `ops->stat` reports `AX_S_IFSOCK`. `ops->setflags` carries O_NONBLOCK like pipefs. `ops->ioctl` can carry FIONREAD etc.
- Everything else is a sockfs entry point taking the `ax_fdtable` and fd (get the inode with `ax_fd_get(t, fd)->dentry->inode`, then check `inode->sb->type` against sockfs's type). [PROPOSAL]
- Path-bound AF_UNIX (`bind` on a filesystem path): `ax_vfs_mknod(dir, name, S_IFSOCK|mode, 0, &d)` works on tmpfs (section 2.5), but the resulting inode belongs to tmpfs, whose `priv` is tmpfs's. A connect by path must find the listener from `(sb->dev, ino)` of that inode. [PROPOSAL] a sockfs-owned table keyed by `(sb->dev, ino)`, entries removed on unlink/close, with a stale-entry check via `ops->revalidate` or on connect (-ECONNREFUSED). Abstract-namespace sockets (leading NUL) need no filesystem node.

### 5.2 Required changes in L07's vfs.h (all additive)
1. Public file ref API plus install: `ax_file_get`, `ax_file_put`, `ax_fd_install` (section 2.3). Required only if SCM_RIGHTS is in scope.
2. A readiness op or equivalent for poll/select (section 2.5). Required only when poll/select/epoll exist, but design it now.
3. Hook chaining, or a rule that sockfs does not use `ax_vfs_set_file_hooks` (claim 4).
4. Optional: let `ops->read/write` see the `ax_file` flags, so O_NONBLOCK need not live in the inode. Not needed if sockets are never opened a second time by path (a socket has one file description unless dup'ed, and dup shares the flags).
5. Locking: nothing exists (section 2.4). The design should state that sockfs is single-CPU safe on the current model and list its shared state.
Version/notice: bump per `vfs.h:20-21`, note to L07.

### 5.3 Required changes in L05's dispatch/syscall headers
1. `syscall.h`: add `X(socket,41) X(connect,42) X(accept,43) X(sendto,44) X(recvfrom,45) X(sendmsg,46) X(recvmsg,47) X(shutdown,48) X(bind,49) X(listen,50) X(getsockname,51) X(getpeername,52) X(socketpair,53) X(setsockopt,54) X(getsockopt,55) X(accept4,288)` to `AX_LINUX_SYSCALLS`. `[HOST-TOOL]` checked with `grep __NR_ /usr/include/asm/unistd_64.h` on Mother: socket 41, connect 42, accept 43, sendto 44, recvfrom 45, sendmsg 46, recvmsg 47, shutdown 48, bind 49, listen 50, getsockname 51, getpeername 52, socketpair 53, setsockopt 54, getsockopt 55, accept4 288. All match this list. They are Linux x86-64 numbers, which is what this project's table uses (`syscall.h:26-135`). All are below `AX_SYS_LINUX_LAST` 511.
2. `syscall_dispatch.h`: new `ax_do_*` prototypes (pattern `:405`) and new backend slots appended to `ax_syscall_ops_t` before `:282` (for example a single `int64_t (*sock)(...)` per call, or one slot per call like pipe2). Appending is safe: tests use designated initializers (`syscall_test.c:84`). Note `shutdown` is already the name of an existing ops slot (`syscall_dispatch.h:268`, the reboot shutdown), so a socket `shutdown` slot needs a different name.
3. `handlers.c`: handlers and `REG` lines (pattern `do_pipe`, `handlers.c:83-98`, `REG` list `:754-822`). Also decide the `-EPIPE` to SIGPIPE hook (section 4.4).
4. `abi_types.h`: constants and struct layouts (section 4.5), plus layout checks.
5. `docs/SYSCALL-KERNEL.md`: regenerate the status table (`status_table.py --check` fails otherwise, `run.sh:44-46`); `docs/SYSCALL-INVENTORY.md` lists syscall numbers too and should get the new rows.
6. Wiring: the real adapter that maps `ops->fd_*` to the calling process's `ax_fdtable` is W11's and not on main (section 4.2 item 4). Socket syscalls need the same current-process context. Until that exists they can only run in host tests and in a QEMU test with a hand-built table.
7. `read`/`write`/`close`/`fcntl`/`dup` on socket fds already route through `fd_read`/`fd_write`/`fd_close`/`fcntl` ops (`handlers.c:27-50`, `syscall_dispatch.h:155,202`), so they work without new syscalls once the backend uses `ax_fd_*`.

## 6. Test patterns

### 6.1 Host build for kernel code (syscall layer): `tests/host/syscall/run.sh`
- Compiles the real handler/dispatcher sources with a stub backend and ASan+UBSan: `clang -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -Ikernel/include tests/host/syscall/syscall_test.c kernel/syscall/{dispatch,usercopy,handlers}.c kernel/core/random.c` (`run.sh:16-18`), then runs the binary (`:19`).
- Scratch dir under `$AX_TMP` or `$AX_CACHE` or `~/.cache/axiovarn`, never `/tmp` (`:4,8,14-15`), cleaned on exit.
- Exit codes: 0 pass, 77 skip when there is no compiler (`:5,10`). Output lines use `AXV-TEST PASS|FAIL name (reason)` markers (`:41-42`).
- Negative control in the script: a wrong-signature op must fail to compile (`:35-42`).
- A stub `ax_syscall_ops_t` is filled by the test, e.g. `.pipe2 = b_pipe2, .fd_close = ...` (`syscall_test.c:84`), and handlers are driven through `ax_syscall_dispatch`.
- `status_table.py --check` at the end (`:45-49`), skipped with a message if no python3.

### 6.2 Host model of a filesystem: `kernel/fs/pipefs` (copy for sockfs)
- Layout: `pipefs.c`, `pipefs.h`, `Makefile`, `test/{test_pipefs.c,host_alloc.c,host_alloc.h}`.
- `make -C kernel/fs/pipefs test` (`Makefile:2,25-26`). The host binary links the test, the host allocator, `pipefs.c` and **all of the real VFS core** `kernel/fs/vfs/*.c` with `-fsanitize=address,undefined -Wall -Wextra -Werror` (`Makefile:10,20-23`). A separate freestanding build `-ffreestanding -fno-builtin ...` (`:8,12-15`) plus `check-undef` (`nm -u`, `:17-18`) proves the kernel object has no libc dependency.
- Test-provided stubs: `ax_log`, `ax_panic` (`test_pipefs.c:11-16`); `ax_alloc`/`ax_free` with an outstanding-allocation counter and failure injection (`host_alloc.c:7-24`, `host_fail_after`); `ax_time_now` (`:26-27`).
- Scheduler stand-in: `ax_wait_until` returns 0 if `cond` is true, otherwise runs a test-supplied `wait_hook` that plays "the other thread", and returns -AX_EINTR after 100 waits so a bug cannot hang the test (`test_pipefs.c:20-29`). `ax_wake` only counts (`:30-31`). So blocking is **modeled, not real**: nothing here proves behavior with real preemption.
- Harness: `EQ(a,b)` counts checks and failures (`:17-18`); each test mounts a fresh instance in `setup` and unmounts in `teardown`, asserting no warnings and `host_outstanding == 0` (`:36-53`); an OOM sweep re-runs each scenario with `host_fail_after = k` for k in 0..119 and requires zero leaks (`:515-525`); final line `pipefs: N checks, M failures`, exit code `failures != 0` (`:539-541`).
- These are unit tests on Mother's userspace (`test_pipefs.c:2`): label results **HOST-MODEL**. [PROPOSAL] copy the layout to `kernel/fs/sockfs/` and `kernel/fs/sockfs/test/`, reuse `host_alloc.*`, mirror the wait stub, and print `AXV-TEST` lines so `tests/host/run-all.sh` can collect them. Do NOT copy the `-fsanitize` flags; follow 6.4.

### 6.3 QEMU ring 3: `tests/qemu/syscall-ring3/{main.c,run.sh,selftest.c}`
- `run.sh` takes `git archive HEAD` of `kernel boot scripts` into a private temp dir (`:39`), overwrites `kernel/core/main.c` with `tests/qemu/syscall-ring3/main.c` and adds `selftest.c` as `kernel/core/syscall_ring3_selftest.c` (`:42-43`), builds with `-DAX_TEST_BUILD` (`:45`), makes an ISO (`:46`) and boots it under QEMU with `timeout 60` (`:47`). **Only committed content is tested** (`git archive HEAD`): uncommitted sockfs code is invisible to it.
- `main.c` (18 lines): init serial, GDT, IDT, exceptions, call `ax_syscall_ring3_selftest()`, then `hlt` forever (`main.c:9-18`). Adding sockfs init for a socket test goes here.
- The guest runs a hand-assembled ring 3 program (`selftest.c:117-150` for the default; `:52-115` is the variant for the real boot ops table, `-DAX_SYSCALL_BOOT`). Each check compares `rax` with the expected value and on mismatch loads the check number into a register and jumps to `fail`.
- **Exit code mechanism:** the guest ends with `reboot(2)` (nr 169, magics `0xfee1dead`, `672274793`, `0x4321fedc`, `selftest.c:102-104`), the test-build shutdown slot (`kernel/syscall/ops_test_shutdown.c`) maps the verdict to QEMU's isa-debug-exit. `run.sh:49` and `:17-19`: **rc 33 = guest passed, rc 35 = guest failed**; anything else (0, 124 timeout) is `RESULT: UNEXPECTED` and exits 1. The guest also prints `AXV-TEST PASS|FAIL syscall.<name>` (`selftest.c:106-109`).
- **Negative controls:** `--negative` flips the verdict instruction (`selftest.c:28-32`) and must give rc 35; `--negative-dispatch` builds the guest against a wrong backend (`run.sh:27`) and must give rc 35 with an `AXV-TEST FAIL` line; others cover random, kill and fixup. `run.sh:53` sets the expected code to 35 whenever a negative flag is given, so a negative that returns 33 fails the script.
- Limits for sockets: this harness has **no VFS, no fd table and no process** (`docs/SYSCALL-KERNEL.md:194`; the `AX_SYSCALL_BOOT` program checks `getpid` gives -ENOSYS, `selftest.c:84-87`). A ring 3 socketpair test therefore needs the overlay `main.c` to create an `ax_fdtable`, register sockfs, and provide `fd_read/fd_write/fd_close/...` ops over that single table (a one-process "adapter"). That is test scaffolding, not the real W11 adapter; label it so. [PROPOSAL]
- Suggested first ring 3 test: `socketpair(AF_UNIX, SOCK_STREAM)` -> write on one end -> read on the other -> compare bytes -> close one end -> read returns 0 -> write on the other returns -EPIPE; plus a negative control that corrupts the compared byte and must exit 35.

### 6.4 Core-dump safety for host tests (Archie's rule, relayed by L10)
Rule: no sanitizer build unless the test binary itself calls `prctl(PR_SET_DUMPABLE, 0)` before `main` (a constructor linked into every host test). A sanitizer report aborts with SIGABRT, which makes systemd-coredump raise a desktop notification; `ulimit -c 0` does not stop that and `PR_SET_DUMPABLE` set before `execve` does not survive it, which is why the call must be inside the test binary. Never provoke SEGV/ABRT/BUS/FPE/ILL on purpose. After any risky run, `coredumpctl list --since -1min` must be empty.
For sockfs host tests [PROPOSAL]: either drop `-fsanitize`, or keep `address,undefined` only with the constructor linked in. The constructor is a few lines: `__attribute__((constructor)) static void ax_no_dump(void) { prctl(PR_SET_DUMPABLE, 0); }` with `<sys/prctl.h>`.
**Finding: the filesystem host tests build with sanitizers and never disable core dumps.** [SR] on main `a1851973` (`git grep -n PR_SET_DUMPABLE main -- tests kernel`, checked over the whole of `tests` and `kernel`):
- Sanitized and **no `PR_SET_DUMPABLE` found** in the test sources: `kernel/fs/pipefs` (`Makefile:10`, `test/test_pipefs.c`), `kernel/fs/lock/Makefile:9`, `kernel/fs/tmpfs/Makefile:9`, `kernel/fs/vfs/Makefile:10` and `kernel/fs/vfs/test/run_integration.sh:13`, `tests/fs/perm/Makefile:12,22`. A sanitizer report in any of these aborts with SIGABRT and can produce a coredump notification. Not exercised by me: I ran none of them.
- Sanitized **and** disabling dumps: the syscall host tests call `prctl(PR_SET_DUMPABLE, 0)` at the top of `main` (`tests/host/syscall/syscall_test.c:189`, `tests/host/syscall/boot_ops_test.c:42`), built with `-fsanitize=address,undefined` at `tests/host/syscall/run.sh:16,30`. Caveat: that is a call inside `main`, not a constructor, so a failure during sanitizer start-up or static initialisation, before `main`, is not covered. Archie's rule asks for a constructor.
- Many other host tests already call it (dma, entropy_hw, exec, sched, usermode, installer, t008, plus shared headers `tests/host/nocore.h:12` and `tests/host/random/nodump.h:11`; `tests/t008/host/t.h:11` and `tests/installer/run-all.sh:116` use a constructor). Reuse `tests/host/nocore.h` (`ax_test_nocore()`) rather than writing a new one.

## 7. Open points for W01 and L10
1. SIGPIPE has no implementation anywhere on main (4.4). Decide who owns the hook (L05) and whether pipes are fixed in the same change.
2. File-hook ownership (claim 4): the lock manager owns the only hook slot. SCM_RIGHTS needs L07's decision on put/close semantics (2.3).
3. poll/select/epoll are unimplemented (2.5); asynchronous servers will not run.
4. Path-bound AF_UNIX lookup needs the `(dev, ino)` registry or an L07 hook (5.1).
5. The process-context adapter is not on main (claim 6, 4.2 item 4); socket syscalls cannot be end-to-end tested through the real dispatcher with real fds yet.
6. (Done) The Linux numbers in 5.3 item 1 match `/usr/include/asm/unistd_64.h` [HOST-TOOL].
7. Everything here is single-CPU: no fd-table or inode locking exists (2.4).
