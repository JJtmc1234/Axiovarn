/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Axiovarn pipefs: anonymous pipes and named FIFOs as an ax_fs_ops provider (type "pipefs").
 * Owner: L07-W04. Freestanding C. Blocking goes through ax_wait_until/ax_wake (axfs/wait.h).
 *
 * Model: a pipe is a bounded ring buffer shared by "ends". Each end is its own ax_inode
 * (S_IFIFO) with its own nonblock flag; the ends' inode lifetime IS the reader/writer count:
 * when the last descriptor on an end goes away the VFS releases the inode and the pipe sees
 * one reader or writer fewer. dup/fork share the ax_file, hence the inode, so they behave.
 *
 *   read:  data -> returns it; empty and no writers -> 0 (EOF); empty with writers -> block,
 *          or -AX_EAGAIN if the end is nonblocking.
 *   write: no readers -> -AX_EPIPE (the syscall layer turns that into SIGPIPE); writes of
 *          <= PIPEFS_PIPE_BUF bytes are atomic (all or nothing, never interleaved); larger
 *          writes may be split. Nonblocking: -AX_EAGAIN when nothing fits (partial count if
 *          some bytes went in).
 *
 * Named FIFOs: mkfifo is create() on a pipefs mount with AX_S_IFIFO in the mode. Opening a
 * FIFO must go through pipefs_open_fifo(), which counts readers/writers, applies the POSIX
 * blocking-open rules and returns a fresh end inode. (Until the VFS has an open op the
 * syscall layer calls it for AX_S_IFIFO inodes.) Other filesystems (tmpfs, ext4) do not
 * store FIFOs yet; pipefs is the only place a FIFO node can live.
 *
 * Mount options: capacity=<bytes>[k|m] (ring size, default 65536).
 */
#ifndef AXFS_PIPEFS_H
#define AXFS_PIPEFS_H

#include <axfs/vfs.h>
#include <axfs/wait.h>

/* errno and AX_O_* come from <ax/syscall.h> and <ax/abi_types.h> through axfs/vfs.h. */
#ifndef AX_O_DIRECT
#define AX_O_DIRECT 0x4000u     /* Linux x86-64 O_DIRECT (040000): packet mode, not supported */
#endif

#define PIPEFS_PIPE_BUF 4096u
#define PIPEFS_DEFAULT_CAPACITY 65536u

int pipefs_register(void);

/* pipe(2): a connected pair on a mounted pipefs. flags may contain AX_O_NONBLOCK (both ends).
 * Each returned inode carries one reference. */
int pipefs_pipe(ax_super *sb, uint32_t flags, ax_inode **rd, ax_inode **wr);

/* open(2) of a FIFO inode (one found by lookup in a pipefs mount). flags: AX_O_RDONLY,
 * AX_O_WRONLY or AX_O_RDWR, optionally AX_O_NONBLOCK. May block (ax_wait_until):
 *   O_RDONLY blocks until a writer has opened, O_WRONLY until a reader has;
 *   nonblocking O_RDONLY succeeds at once, nonblocking O_WRONLY with no reader is -AX_ENXIO;
 *   O_RDWR never blocks. -AX_EINTR if the wait was interrupted (nothing is left counted). */
int pipefs_open_fifo(ax_inode *fifo, uint32_t flags, ax_inode **end);

/* pipe2(2) for the syscall layer. Creates a pipe on pipefs's built-in internal superblock (no
 * mount needed), installs the read end then the write end in t, and stores the descriptors in
 * kfds[0] (read) and kfds[1] (write). flags: AX_O_CLOEXEC and/or AX_O_NONBLOCK; anything else is
 * -AX_EINVAL (AX_O_DIRECT packet mode is not implemented). If the second descriptor cannot be
 * installed (-AX_EMFILE) the first is closed again and nothing is left behind. */
int ax_pipefs_pipe2(ax_fdtable *t, int kfds[2], unsigned flags);

/* fcntl(F_SETFL, O_NONBLOCK) for an end inode. */
int pipefs_set_nonblock(ax_inode *end, int on);

#endif
