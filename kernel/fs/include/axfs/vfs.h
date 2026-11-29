/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * axfs/vfs.h - Axiovarn VFS public API and the contract every filesystem codes to.
 *
 * Owner: L07-W01.  Version: AX_VFS_API_VERSION below.  Freestanding C: only the
 * compiler-provided <stdint.h>/<stddef.h>, no libc.  Memory comes from the
 * ax_alloc/ax_free hooks, which the host test harness and the kernel heap each provide.
 *
 * Conventions
 *  - Functions returning int return 0 (or a byte count where stated) on success and a
 *    negative -AX_Exxx on failure.
 *  - Lifetime: every ax_inode is reference counted.  Whoever receives an inode pointer
 *    from lookup/create/mount owns one reference and drops it with ax_inode_put().
 *    When the count reaches zero the VFS calls ops->release(inode) and the filesystem
 *    frees its private data; the VFS frees the ax_inode itself.
 *  - No locking yet (single threaded host tests).  The plan for adding it is in the
 *    LOCKING PLAN section at the end of this file.
 *  - Names are NUL terminated, at most AX_NAME_MAX bytes, never contain '/'.
 *
 * STATUS: this header is the published contract.  Additive changes only after
 * siblings start coding to it; breaking changes need a version bump and a note to L07.
 */
#ifndef AXFS_VFS_H
#define AXFS_VFS_H

#include <stddef.h>
#include <stdint.h>
#include <ax/syscall.h>     /* AX_E* errno enum (Linux numbers), AX_NAME_MAX, AX_PATH_MAX */
#include <ax/abi_types.h>   /* AX_O_* open flags (Linux values), ABI struct layouts */
#include <ax/alloc.h>   /* ax_alloc, ax_free */
#include <ax/log.h>     /* ax_log, ax_panic */
#include <ax/time_now.h> /* ax_time_now: filesystems stamp atime/mtime/ctime with it (0 if no clock yet) */

#ifdef __cplusplus
extern "C" {
#endif

#define AX_VFS_API_VERSION 1

/* ---- errors -------------------------------------------------------------------------
 * Negative errno style.  The AX_E* names and their Linux x86-64 numbers are defined once, by
 * <ax/syscall.h> (an enum, so they cannot be tested with #ifdef: never write local fallback
 * #defines, they would break that header).  ABI structure layouts and the Linux O_* values
 * come from <ax/abi_types.h>.  vfs.h adds only AX_OK and VFS-private values. */
#define AX_OK          0

#ifndef AX_NAME_MAX
#define AX_NAME_MAX   255
#endif
#ifndef AX_PATH_MAX
#define AX_PATH_MAX  4096
#endif
#define AX_FD_MAX     256  /* per-table limit, compile-time for now */

/* Memory and logging hooks live in <ax/alloc.h> and <ax/log.h> (stub contracts).
 * Build with -Ikernel/include -Ikernel/fs/include. */

/* ---- forward declarations ---------------------------------------------------------- */
typedef struct ax_blockdev ax_blockdev;   /* defined by kernel/fs/blockdev (W03) */
typedef struct ax_inode    ax_inode;
typedef struct ax_super    ax_super;
typedef struct ax_dentry   ax_dentry;
typedef struct ax_file     ax_file;
typedef struct ax_mount    ax_mount;
struct ax_poll_table;               /* see ax_poll_wait below */
struct ax_statfs;                   /* abi_types.h */

/* ---- mode bits (POSIX layout) ------------------------------------------------------ */
/* low 12 bits: permission bits plus setuid/setgid/sticky, same as POSIX */

/* ---- directory entry types (ax_dirent.type) ---------------------------------------- */
/* AX_DT_* directory entry types come from ax/abi_types.h */

typedef struct ax_dirent {
    uint64_t ino;
    uint8_t  type;                      /* AX_DT_* */
    char     name[AX_NAME_MAX + 1];
} ax_dirent;

typedef struct ax_vfs_stat {
    uint64_t ino;
    uint32_t mode;                      /* AX_S_IF* | permission bits */
    uint32_t nlink;
    uint32_t uid, gid;
    uint64_t size;
    uint64_t blocks;                    /* 512-byte units */
    uint64_t atime, mtime, ctime;       /* seconds since 1970-01-01 UTC */
    uint64_t dev;                       /* id of the mount's superblock */
    uint64_t rdev;                      /* for device nodes */
} ax_vfs_stat_t;
/* The VFS's internal stat record (seconds-only times).  It is NOT struct ax_stat, the 144-byte
 * user ABI layout in <ax/abi_types.h>; the syscall adapter converts between them.  Encodings
 * follow the Linux/glibc conventions the ABI uses: ino is the filesystem's own number (unique
 * within a superblock), dev is the superblock id, and rdev (also ax_inode.rdev and the mknod
 * argument) is a Linux dev_t, built and split with AX_MKDEV/AX_MAJOR/AX_MINOR from
 * <ax/abi_types.h> as soon as that header provides them. */

/* ---- attribute changes (chmod/chown/utimes/truncate) -------------------------------- */
#define AX_ATTR_MODE  0x01u   /* permission bits only (low 12); the file type never changes */
#define AX_ATTR_UID   0x02u
#define AX_ATTR_GID   0x04u
#define AX_ATTR_SIZE  0x08u   /* handled by the VFS through the truncate op, not setattr */
#define AX_ATTR_ATIME 0x10u
#define AX_ATTR_MTIME 0x20u
typedef struct ax_setattr {
    uint32_t valid;                     /* AX_ATTR_* bits that are set */
    uint32_t mode, uid, gid;
    uint64_t size;
    uint64_t atime, mtime;
} ax_setattr;

/* ---- filesystem operations --------------------------------------------------------- */
/*
 * A filesystem fills one ax_fs_ops.  Any op it does not support is NULL: the VFS then
 * returns -AX_ENOSYS, except that write-type ops (write, create, unlink, mkdir, rmdir,
 * rename, symlink, truncate) on a read only filesystem return -AX_EROFS.
 * An fs marks itself read only by setting AX_FS_RDONLY in ax_fs_type.flags, or sets
 * sb->flags |= AX_SB_RDONLY at mount time (e.g. a corrupt journal, or "ro" in opts).
 */
typedef struct ax_fs_ops {
    /* Mount: parse opts (comma separated "key=value", may be NULL), read the on-disk
     * superblock from bdev (NULL for memory filesystems such as tmpfs), fill *sb
     * (sb->ops is already set by the VFS to these ops; set sb->priv, sb->block_size)
     * and return the root directory inode with one reference in *root. */
    int  (*mount)(ax_blockdev *bdev, const char *opts, ax_super *sb, ax_inode **root);
    /* Unmount: flush and free everything in sb->priv.  Called after all inodes were put. */
    void (*unmount)(ax_super *sb);
    int  (*sync)(ax_super *sb);

    /* Find "name" in dir.  -AX_ENOENT if absent. *out gets one reference. */
    int  (*lookup)(ax_inode *dir, const char *name, ax_inode **out);
    /* Read up to n bytes at off.  Returns bytes read (0 at/after EOF) or -AX_E*. */
    int64_t (*read)(ax_inode *ino, uint64_t off, void *buf, size_t n);
    /* Write n bytes at off, growing the file as needed.  Returns bytes written or -AX_E*. */
    int64_t (*write)(ax_inode *ino, uint64_t off, const void *buf, size_t n);
    /* Directory iteration.  *cookie starts at 0 and is opaque to the caller; the fs
     * advances it.  Returns 1 and fills *out when an entry was produced, 0 at the end,
     * negative on error.  "." and ".." are produced by the filesystem if it has them;
     * the VFS does not synthesize them. */
    int  (*readdir)(ax_inode *dir, uint64_t *cookie, ax_dirent *out);
    int  (*create)(ax_inode *dir, const char *name, uint32_t mode, ax_inode **out);
    int  (*mkdir)(ax_inode *dir, const char *name, uint32_t mode, ax_inode **out);
    int  (*unlink)(ax_inode *dir, const char *name);
    int  (*rmdir)(ax_inode *dir, const char *name);
    int  (*rename)(ax_inode *old_dir, const char *old_name,
                   ax_inode *new_dir, const char *new_name);
    int  (*symlink)(ax_inode *dir, const char *name, const char *target, ax_inode **out);
    /* Read a symlink target into buf (not NUL terminated). Returns length or -AX_E*. */
    int64_t (*readlink)(ax_inode *ino, char *buf, size_t n);
    int  (*truncate)(ax_inode *ino, uint64_t size);
    int  (*stat)(ax_inode *ino, ax_vfs_stat_t *out);
    /* Last reference gone: free ino->priv.  The VFS frees the ax_inode afterwards.
     * Must not fail.  For unlinked-but-open files the fs frees the on-disk data here
     * (it knows nlink == 0 through its own bookkeeping). */
    void (*release)(ax_inode *ino);

    /* Added after v1 (additive, append-only; NULL = unsupported -> -AX_ENOSYS). */
    /* Hard link: make "name" in dir another name for target (same superblock, not a
     * directory; the VFS checks both).  The fs bumps target->nlink and stamps ctime. */
    int  (*link)(ax_inode *dir, const char *name, ax_inode *target);
    /* Apply the non-size fields selected by attr->valid.  The fs updates the inode
     * fields (mode, uid, gid, times) and ctime, and persists them. */
    int  (*setattr)(ax_inode *ino, const ax_setattr *attr);
    /* Optional per-open hook, called by ax_fd_open/ax_fd_open_in with the full open
     * flags before the file is installed (FIFOs: count readers/writers, may sleep, wait for
     * the other end).  Return 0 to proceed, -AX_E* to fail the open.  To give this open
     * its own inode (a pipe end), store it with one reference in *replace: the VFS then
     * uses an anonymous dentry for it and owns that reference.  *replace is NULL on entry.
     * O_TRUNC is applied by the VFS afterwards, to whichever inode ends up opened. */
    int  (*open)(ax_inode *ino, uint32_t flags, ax_inode **replace);
    /* Optional fcntl(F_SETFL) hook: ax_fd_set_flags calls it with the file's new full flag
     * word (O_APPEND/O_NONBLOCK already merged, access mode unchanged) on the inode the file
     * has open (a replaced pipe end, say).  A nonzero return refuses the change. */
    int  (*setflags)(ax_inode *ino, uint32_t flags);
    /* Create a special file (device node, FIFO, socket) or a regular file.  mode carries the
     * AX_S_IF* type plus permission bits; rdev is the device number for AX_S_IFCHR/AX_S_IFBLK
     * (0 otherwise).  The fs stores rdev, sets ino->rdev and reports it in ax_vfs_stat_t.rdev.  The
     * VFS has already checked the type (see ax_vfs_mknod) and read-only status. */
    int  (*mknod)(ax_inode *dir, const char *name, uint32_t mode, uint64_t rdev, ax_inode **out);
    /* Optional freshness check, called when a lookup is answered from the dentry cache.
     * Return 0 if the inode is still valid, nonzero if it is stale (a vanished process, a
     * changed network file).  A stale hit drops the dentry and the lookup is retried once
     * against the filesystem's lookup op; the fresh result is trusted without a second check. */
    int  (*revalidate)(ax_inode *ino);
    /* Device/control request on an open file.  cmd is the request number; karg is a KERNEL
     * pointer (or NULL): the caller (syscall layer) has already copied user memory in and
     * will copy results out, so the filesystem never touches user addresses.  The meaning
     * and size of *karg is defined by cmd.  Returns 0 or a positive value on success, a
     * negative -AX_E* on failure (-AX_EINVAL for a cmd it does not know).  file is the open
     * file description, giving access to flags, offset and the dentry.
     * What karg is, by kind of request (decided by the syscall layer's dispatcher, never by the
     * filesystem, and never user memory):
     *   - pointer requests: a kernel staging buffer sized by the dispatcher (legacy table or _IOC
     *     decode, at most 4096 bytes) that the filesystem reads and/or writes in place;
     *   - by-value requests (TIOCSCTTY, TCSBRK, TCXONC, TCFLSH, TIOCSIG): the integer itself,
     *     arriving as karg = (void *)(uintptr_t)value, to be read back with (uintptr_t)karg;
     *   - requests without an argument (TIOCNOTTY): karg is NULL. */
    int  (*ioctl)(ax_inode *ino, ax_file *file, unsigned long cmd, void *karg);

    /* ---- Optional, added later (additive, append-only; NULL = the default named below) ---- */
    /* poll(2) readiness.  Returns the ready events (revents, AX_POLL* values) for `events` plus
     * AX_POLLERR/AX_POLLHUP as they apply, and registers every channel whose wake could change the
     * answer with ax_poll_wait(pt, chan); pt may be NULL (just report).  It runs inside a wait
     * condition with interrupts off: it must not sleep, allocate or take a sleeping lock (loads and
     * compares only), and may run several times.  Producers change their state first and call
     * ax_wake(chan) after.  NULL: see ax_vfs_poll. */
    unsigned (*poll)(ax_inode *ino, ax_file *file, unsigned events, struct ax_poll_table *pt);
    /* fallocate(2): mode 0 allocates and extends the file, other Linux modes (KEEP_SIZE 1,
     * PUNCH_HOLE 2, COLLAPSE 8, ZERO_RANGE 0x10, INSERT 0x20) as the filesystem supports,
     * -AX_EOPNOTSUPP otherwise.  Regular files only; the VFS has checked write access.  NULL:
     * -AX_ENOSYS from ax_vfs_fallocate (the syscall layer then falls back to truncate for mode 0). */
    int  (*fallocate)(ax_inode *ino, int mode, uint64_t off, uint64_t len);
    /* statfs(2): fill f_type, f_bsize, f_blocks, f_bfree, f_bavail, f_files, f_ffree, f_namelen,
     * f_frsize.  The VFS fills f_fsid and f_flags.  NULL: -AX_ENOSYS from ax_vfs_statfs. */
    int  (*statfs)(ax_super *sb, struct ax_statfs *out);
    /* Read/write with the open file description, for inodes shared by several opens that need the
     * per-open state (O_NONBLOCK and O_APPEND come from file->flags): consoles, ttys, pty slaves.
     * The op uses and advances file->offset itself.  ax_fd_read/ax_fd_write call these when
     * non-NULL, else the positional read/write; pread/pwrite always use the positional ops. */
    int64_t (*fread)(ax_inode *ino, ax_file *file, void *buf, size_t n);
    int64_t (*fwrite)(ax_inode *ino, ax_file *file, const void *buf, size_t n);
    /* Remount (see ax_vfs_remount): apply the driver's own option tokens (the generic ones were
     * removed by the VFS; only tokens present change, absent ones keep their value).  All or
     * nothing: on a nonzero return nothing may have changed (tmpfs: -AX_EINVAL when size= or
     * nr_inodes= is below the current use, or a value is malformed).  NULL: the fs cannot be
     * reconfigured; ax_vfs_remount then gives -AX_EINVAL for a non-empty driver option text. */
    int  (*remount)(ax_super *sb, const char *opts);
} ax_fs_ops;

/* ---- filesystem type registry ------------------------------------------------------ */
#define AX_FS_RDONLY   0x1u   /* the driver can never write (iso9660) */
#define AX_FS_NODEV    0x2u   /* needs no block device (tmpfs, devfs) */
#define AX_FS_NONEGCACHE 0x4u /* never cache "does not exist": names may appear later (procfs /proc/<pid>) */

typedef struct ax_fs_type {
    const char *name;                   /* "tmpfs", "fat32", "iso9660", "ext4" */
    uint32_t    flags;                  /* AX_FS_* */
    const ax_fs_ops *ops;
    struct ax_fs_type *next;            /* owned by the VFS registry */
} ax_fs_type;

int         ax_vfs_register_fs(ax_fs_type *type);   /* -AX_EEXIST if name taken */
ax_fs_type *ax_vfs_find_fs(const char *name);

/* ---- superblock and inode ---------------------------------------------------------- */
#define AX_SB_RDONLY 0x1u
#define AX_SB_NOCASE 0x2u   /* case-insensitive names; set by the "nocase" mount option */
/*
 * AX_SB_NOCASE: names that differ only in case denote the same entry.  Default is case
 * sensitive.  The VFS parses the "nocase" option (comma separated, like "ro") and sets the
 * flag before ops->mount runs, so the driver can see it in sb->flags.  Drivers must fold
 * names when comparing (lookup, create's EEXIST check, rename, unlink) and keep the stored
 * spelling.  The dentry cache folds ASCII only; folding beyond ASCII is the driver's job,
 * and a cache miss just falls through to the driver's lookup.
 */

struct ax_super {
    const ax_fs_type *type;
    const ax_fs_ops  *ops;
    ax_blockdev *bdev;                  /* NULL for NODEV filesystems */
    uint32_t     flags;                 /* AX_SB_* */
    uint32_t     block_size;            /* filled by fs->mount */
    uint64_t     dev;                   /* unique id, assigned by the VFS */
    void        *priv;                  /* filesystem private */
    ax_inode    *root;                  /* the mount's root inode (VFS holds a reference) */
    uint32_t     open_inodes;           /* live ax_inode count (diagnostics) */
    char         source[64];            /* what was mounted, for the mounts file; see below */
    void        *mount_data;            /* fsdata from ax_vfs_mount_ex; valid only inside ops->mount, NULL after */
    uint32_t     anon_dentries;         /* open files on replaced inodes (pipe ends); they pin the mount */
};

struct ax_inode {
    ax_super *sb;
    uint64_t  ino;                      /* unique within sb */
    uint32_t  mode;                     /* AX_S_IF* | perms */
    uint32_t  nlink;
    uint32_t  uid, gid;
    uint64_t  size;
    uint64_t  atime, mtime, ctime;
    uint32_t  refcount;                 /* managed only by ax_inode_get/put */
    uint32_t  flags;                    /* reserved, 0 */
    void     *priv;                     /* filesystem private */
    uint64_t  rdev;                     /* device number of AX_S_IFCHR/AX_S_IFBLK inodes, else 0 */
};

/* Filesystems build inodes with this; returns one reference, zeroed, or NULL. */
ax_inode *ax_inode_new(ax_super *sb, uint64_t ino, uint32_t mode);
ax_inode *ax_inode_get(ax_inode *ino);  /* +1 reference, returns ino (NULL-safe) */
void      ax_inode_put(ax_inode *ino);  /* -1; at zero: ops->release then free (NULL-safe) */

/* ---- dentry cache ------------------------------------------------------------------ */
/*
 * A dentry names an inode under a parent.  Negative dentries (inode == NULL) cache
 * "does not exist".  The cache is advisory: filesystems stay the source of truth, and
 * every mutating VFS call (create, unlink, rename, ...) updates or drops entries.
 */
struct ax_dentry {
    char       name[AX_NAME_MAX + 1];
    ax_dentry *parent;                  /* NULL only for a mount root */
    ax_inode  *inode;                   /* owns one reference; NULL = negative */
    uint32_t   refcount;
    uint32_t   hash;                    /* of name, for the child table */
    ax_dentry *next_sibling;
    ax_dentry *children;
    ax_mount  *mount;                   /* mount this dentry belongs to */
    uint32_t   flags;                   /* AX_DENTRY_* (VFS internal) */
};
#define AX_DENTRY_CACHED 0x1u           /* the cache owns one reference on this dentry */
#define AX_DENTRY_UNHASHED 0x2u         /* detached from its parent's cache; still valid for holders */
#define AX_DENTRY_ANON 0x4u             /* anonymous: made for a replaced inode, in no tree; counted in sb->anon_dentries */

ax_dentry *ax_dentry_new(ax_dentry *parent, const char *name, ax_inode *ino);
ax_dentry *ax_dentry_get(ax_dentry *d);
void       ax_dentry_put(ax_dentry *d);
/* Cached child of parent, or NULL.  Returns a new reference. */
ax_dentry *ax_dentry_find(ax_dentry *parent, const char *name);
/* Lookup through the cache, falling back to fs->lookup and caching the result
 * (a miss is cached as a negative dentry).  *out gets a reference; for a negative
 * result returns -AX_ENOENT and leaves *out NULL.  Does NOT cross mounts downward: path
 * walk (W02) does that with ax_vfs_mounted_root().
 * "." and ".." are synthesized here and never reach the filesystem's lookup op, so
 * filesystems need not store them (FAT32 roots have none).  ".." of a mount root is the
 * parent of the mounted-on directory (climbing through stacked mounts); ".." of the
 * absolute root is the root itself.  Note ax_vfs_lookup() (inode level) does NOT
 * synthesize them; use the dentry level call for path resolution. */
int        ax_dentry_lookup(ax_dentry *parent, const char *name, ax_dentry **out);
void       ax_dentry_invalidate(ax_dentry *parent, const char *name);
/* For filesystems that learn of a change behind the VFS's back (devfs/procfs nodes
 * vanishing, a network or removable fs).  Drops the cached dentry `name` under every
 * cached directory of `sb` whose inode number is parent_ino; name NULL drops all cached
 * children of that directory.  Unreferenced entries are freed; entries still in use (open
 * files, a cwd) are detached (AX_DENTRY_UNHASHED): holders keep their inode, but new
 * lookups ask the filesystem again.  Returns how many dentries were dropped or detached
 * (0 = nothing was cached), or -AX_EINVAL. */
int        ax_vfs_invalidate(ax_super *sb, uint64_t parent_ino, const char *name);

/* ---- mount table ------------------------------------------------------------------- */
/* Per-mount flags are AX_MS_* values from <ax/abi_types.h>.  The mount option string is parsed for
 * the generic tokens ro rw nosuid suid nodev dev noexec exec noatime atime nodiratime relatime
 * norelatime strictatime nosymfollow sync async dirsync mand nomand (last one wins); they become
 * ax_mount.flags.  Every other token (size=, capacity=, nocase, ...) is the driver's: it reaches the
 * driver unchanged and is also kept in ax_mount.opts (bounded, tokens that do not fit are dropped).
 * Enforcement is by the owner of each flag: RDONLY by the VFS (it is the superblock's read-only bit,
 * one mount per superblock), NOSYMFOLLOW by the path walker, NOSUID/NOEXEC by exec, NODEV by device
 * open, the atime flags by the read path.  Here they are stored and reported. */
#define AX_VFS_OPTS_MAX 256
#define AX_VFS_MS_MASK (AX_MS_RDONLY | AX_MS_NOSUID | AX_MS_NODEV | AX_MS_NOEXEC | AX_MS_SYNCHRONOUS | \
                        AX_MS_MANDLOCK | AX_MS_DIRSYNC | AX_MS_NOSYMFOLLOW | AX_MS_NOATIME | \
                        AX_MS_NODIRATIME | AX_MS_RELATIME | AX_MS_STRICTATIME)
struct ax_mount {
    ax_super  *sb;
    ax_dentry *root;                    /* root dentry of the mounted fs */
    ax_dentry *mountpoint;              /* dentry covered; NULL for the root mount */
    ax_mount  *parent;                  /* mount containing mountpoint */
    ax_mount  *next;
    char       target[AX_PATH_MAX > 256 ? 256 : AX_PATH_MAX]; /* informational path */
    uint32_t   id;                      /* unique, never reused; see ax_mount_info.id */
    uint32_t   flags;                   /* AX_MS_* per-mount flags, see AX_VFS_MS_MASK; use ax_vfs_mount_flags() */
    char       opts[AX_VFS_OPTS_MAX];   /* driver-specific options (generic mount flags removed) */
};

/* Mount type "fstype" on bdev (may be NULL for AX_FS_NODEV types).  mountpoint is a
 * directory dentry, or NULL to establish the root filesystem (only once).
 * -AX_ENODEV unknown type, -AX_ENOTDIR mountpoint not a directory, -AX_EBUSY if the
 * mountpoint is already covered, -AX_EINVAL bdev missing for a block fs. */
int ax_vfs_mount(const char *fstype, ax_blockdev *bdev, const char *opts,
                 ax_dentry *mountpoint, ax_mount **out);
/* Same, plus a filesystem specific argument that does not fit in the options string (an
 * overlay's layer roots, say).  fsdata reaches ops->mount as sb->mount_data, valid only for
 * the duration of that call and owned by the caller; the VFS clears it afterwards. */
int ax_vfs_mount_ex(const char *fstype, ax_blockdev *bdev, const char *opts, void *fsdata,
                    ax_dentry *mountpoint, ax_mount **out);
/* -AX_EBUSY while the mount is in use: a dentry other than the root is referenced (open files,
 * working directories) or still cached below the pruned root, an open file sits on a replaced
 * inode (a pipe end, sb->anon_dentries), or another mount sits on top.  File locks need an open
 * file and so pin the mount through it. */
int ax_vfs_umount(ax_mount *m);
int ax_vfs_sync_all(void);

/* Mount table iteration (procfs "mounts" file).  Calls cb once per mount, oldest first, with
 * a description valid only during the call.  A nonzero return from cb stops the walk and is
 * returned.  cb must not mount, umount or otherwise change the table. */
typedef struct ax_mount_info {
    const char *path;                   /* absolute path of the mountpoint, "/" for the root mount */
    const char *fstype;                 /* "tmpfs", "fat32", ... */
    const char *source;                 /* ax_vfs_mount_set_source() text, else the type name or "unknown" */
    uint32_t    flags;                  /* AX_SB_* (AX_SB_RDONLY also set for AX_FS_RDONLY types) */
    uint64_t    dev;                    /* the superblock id reported in ax_vfs_stat_t.dev */
    /* Added later (append-only): */
    uint32_t    id;                     /* unique mount id, never reused, starting at 1 */
    uint32_t    parent_id;              /* id of the mount holding the mountpoint (own id for the root mount) */
    const char *root;                   /* path of the mount's root inside its filesystem: always "/" (no bind mounts) */
    ax_mount   *mount;                  /* the mount itself, valid only during the callback */
    uint32_t    mnt_flags;              /* per-mount AX_MS_* flags, as ax_vfs_mount_flags() */
    const char *opts;                   /* driver-specific option text ("" if none), valid during the callback */
} ax_mount_info;
typedef int (*ax_mount_cb)(const ax_mount_info *info, void *ctx);
int  ax_mount_iter(ax_mount_cb cb, void *ctx);
/* The caller that knows the device path (e.g. "/dev/vda1") records it for ax_mount_iter. */
void ax_vfs_mount_set_source(ax_mount *m, const char *source);
/* The effective per-mount flags: the stored ones, plus AX_MS_RDONLY when the superblock is read-only
 * for any reason (media, driver, AX_FS_RDONLY type). */
uint32_t ax_vfs_mount_flags(const ax_mount *m);
/* Replace the per-mount flags (the flags word of mount(2), which arrives apart from the option
 * string).  -AX_EINVAL for bits outside AX_VFS_MS_MASK.  Changing AX_MS_RDONLY changes the
 * superblock's read-only bit: rw to ro syncs the driver first; ro to rw is -AX_EROFS if the type is
 * AX_FS_RDONLY or the superblock was read-only for another reason than this mount's flag.  There is
 * no write gate yet, so writers already inside the filesystem are not waited for. */
int      ax_vfs_mount_set_flags(ax_mount *m, uint32_t ms_flags);
/* mount(2) MS_REMOUNT: flags word plus the data string.  The data's generic tokens are ignored (the flags
 * word is the truth); its driver tokens go to the driver's remount op and are merged into ax_mount.opts
 * by key (a repeated key replaces the old token).  All or nothing: if the flag change or the driver
 * refuses, nothing is changed.  -AX_EINVAL for bad flag bits or for driver options on a driver with no
 * remount op, -AX_EROFS for ro to rw on an AX_FS_RDONLY type, or the driver's error. */
int      ax_vfs_remount(ax_mount *m, uint32_t ms_flags, const char *opts);
/* 1 if tok[0..len) is one of the generic mount tokens the VFS itself understands (ro rw nosuid suid nodev dev
 * noexec exec noatime atime nodiratime relatime norelatime strictatime nosymfollow sync async dirsync mand
 * nomand), 0 otherwise.  Drivers that reject unknown keys (tmpfs) use it, because mount() hands them the full
 * option string. */
/* Block device claims.  A mount holds its device (sb->bdev) for as long as it exists; the claim is the mount
 * itself, so a failed mount or an umount can never leak one.  A second mount of the same ax_blockdev is allowed
 * only if BOTH mounts are read-only (the new one by its "ro" option / flags or an AX_FS_RDONLY type, the old one
 * as it is now); otherwise -AX_EBUSY, checked before the driver sees the device (a writable driver may write at
 * mount time: journal replay, dirty flag).  ax_vfs_mount_set_flags/ax_vfs_remount from read-only to read-write
 * return -AX_EBUSY while another mount holds the same device.  NODEV mounts hold nothing.
 * ax_vfs_bdev_claim(bd): 0 = nobody holds bd, 1 = held only by read-only mounts, 2 = held by a writable mount
 * (raw writers must be refused then; raw readers see an inconsistent view only for 2). */
int      ax_vfs_bdev_claim(const ax_blockdev *bd);
/* Optional alias test: fn(a, b) != 0 if the two devices share storage (a partition and its whole disk, two
 * windows that overlap, two loop devices on one file).  Called with a != b only; pointer identity is always
 * checked first.  The registry (W03) supplies it.  It runs in the mount path, may not mount or sleep for long, and
 * must be symmetric.  -AX_EBUSY if one is set; NULL clears.  With no hook only identical pointers conflict. */
typedef int (*ax_vfs_bdev_overlap_fn)(const ax_blockdev *a, const ax_blockdev *b);
int      ax_vfs_set_bdev_overlap(ax_vfs_bdev_overlap_fn fn);
int      ax_vfs_opt_is_generic(const char *tok, size_t len);
/* Record the device number (AX_MKDEV(major, minor) of the source block device, known to the device
 * registry, not to the VFS).  It replaces the superblock's synthetic id, so it is what stat reports
 * as st_dev and what mountinfo prints as major:minor.  Call right after ax_vfs_mount, before any file
 * is opened (locks and caches key on the id).  -AX_EINVAL for 0, -AX_EBUSY if a mount of a DIFFERENT device uses
 * it; a second (read-only) mount of the same ax_blockdev gets the same number, as on Linux.
 * Synthetic ids have major 0, so they never collide with real block devices. */
int      ax_vfs_mount_set_devno(ax_mount *m, uint64_t dev);
/* The mount whose superblock is sb (the newest if it is mounted more than once), or NULL. */
ax_mount *ax_vfs_mount_of_sb(const ax_super *sb);

/* "auto" filesystem type: ax_vfs_mount("auto", bdev, opts, ...) asks a registered resolver which
 * driver names to try for bdev.  The VFS does not depend on any probe library: the resolver is
 * installed by whoever owns it (kernel init).  Candidates are tried in order; the next one is tried
 * only when a name is not registered or the driver says -AX_ENODEV ("not mine").  Any other
 * error (bad option, I/O error, -AX_EUCLEAN, -AX_EROFS) is returned at once, so a damaged or
 * mistyped mount never silently succeeds as another type.  The resolver returns -AX_ENOTSUP for
 * recognised but unmountable contents (swap, LUKS, LVM, md, ...) and -AX_EINVAL for unrecognised;
 * the VFS passes either through.  No resolver set: -AX_ENODEV.  It must only read, never mount. */
#define AX_VFS_AUTO_MAX 4
typedef struct ax_vfs_auto_result {
    const char *types[AX_VFS_AUTO_MAX + 1];   /* NULL terminated static names, best first */
    char        opts[128];                    /* options handed to the drivers (resolver-private tokens removed) */
} ax_vfs_auto_result;
typedef int (*ax_vfs_auto_fn)(ax_blockdev *bdev, const char *opts, ax_vfs_auto_result *out);
int ax_vfs_set_auto_resolver(ax_vfs_auto_fn fn);   /* -AX_EBUSY if one is set; NULL clears */

/* ---- poll, fallocate, statfs (see the optional ops in ax_fs_ops) ---------------------------- */
/* Wake channels collected by poll ops for the caller (the poll syscall waits on them).  The
 * caller zeroes the table; at most 16 channels are kept, a 17th sets overflow (the caller then
 * falls back to rescanning on a timer: a dropped channel costs latency, never a wakeup). */
#define AX_POLL_MAX_CHANS 16
struct ax_poll_table {
    void    *chan[AX_POLL_MAX_CHANS];
    unsigned n;
    unsigned overflow;
};
/* Register chan (any address, as for ax_wake).  pt may be NULL; registering a channel twice is a no-op. */
void     ax_poll_wait(struct ax_poll_table *pt, void *chan);
/* Readiness of an open file.  With a poll op: its answer.  Without: regular files and directories
 * are always ready for what the open mode allows (readable: AX_POLLIN|AX_POLLRDNORM, writable:
 * AX_POLLOUT|AX_POLLWRNORM, limited to `events`); other files likewise. */
unsigned ax_vfs_poll(ax_file *f, unsigned events, struct ax_poll_table *pt);
/* -AX_EBADF (NULL or not opened for writing), -AX_EROFS, -AX_ENODEV (not a regular file),
 * -AX_ENOSYS (no op).  Mode semantics belong to the op. */
int      ax_vfs_fallocate(ax_file *f, int mode, uint64_t off, uint64_t len);
/* Zeroes *out, calls the op, then sets f_fsid (from sb->dev) and f_flags (AX_ST_RDONLY). -AX_ENOSYS without an op. */
int      ax_vfs_statfs(ax_super *sb, struct ax_statfs *out);

/* Mount crossing helpers for path walk.
 *  ax_vfs_mounted_root(d): if d is a mountpoint, the root dentry of the mount on it
 *    (new reference), else NULL.
 *  ax_vfs_mount_of(d): the mount a dentry lives in.
 *  ax_vfs_root(): root dentry of the root mount (new reference), NULL if none mounted. */
ax_dentry *ax_vfs_mounted_root(ax_dentry *d);
ax_mount  *ax_vfs_mount_of(const ax_dentry *d);
ax_dentry *ax_vfs_root(void);

/* ---- inode level operations (dispatch + checks; callers in path/perm use these) ----- */
int     ax_vfs_lookup(ax_inode *dir, const char *name, ax_inode **out);
int64_t ax_vfs_read(ax_inode *ino, uint64_t off, void *buf, size_t n);
int64_t ax_vfs_write(ax_inode *ino, uint64_t off, const void *buf, size_t n);
int     ax_vfs_readdir(ax_inode *dir, uint64_t *cookie, ax_dirent *out);
int     ax_vfs_create(ax_dentry *dir, const char *name, uint32_t mode, ax_dentry **out);
int     ax_vfs_mkdir(ax_dentry *dir, const char *name, uint32_t mode, ax_dentry **out);
int     ax_vfs_unlink(ax_dentry *dir, const char *name);
int     ax_vfs_rmdir(ax_dentry *dir, const char *name);
int     ax_vfs_rename(ax_dentry *old_dir, const char *old_name,
                      ax_dentry *new_dir, const char *new_name);   /* -AX_EXDEV across mounts */
int     ax_vfs_symlink(ax_dentry *dir, const char *name, const char *target, ax_dentry **out);
/* mode's type must be AX_S_IFCHR, AX_S_IFBLK, AX_S_IFIFO, AX_S_IFSOCK or AX_S_IFREG (a zero
 * type means regular); directories and symlinks have their own calls, so any other type gives
 * -AX_EPERM.  Bits outside the type and 07777 give -AX_EINVAL.  -AX_EROFS on read only,
 * -AX_ENOSYS if the fs has no mknod, -AX_EEXIST if the name is taken.  Permission policy
 * (only privileged callers may make device nodes) is the caller's job (W09). */
int     ax_vfs_mknod(ax_dentry *dir, const char *name, uint32_t mode, uint64_t rdev, ax_dentry **out);
int64_t ax_vfs_readlink(ax_inode *ino, char *buf, size_t n);
int     ax_vfs_truncate(ax_inode *ino, uint64_t size);
/* Dispatch to the fs ioctl op on file's inode.  -AX_ENOTTY if the fs has none, -AX_EBADF for
 * a NULL file.  karg is a kernel pointer (see ax_fs_ops.ioctl). */
int     ax_vfs_ioctl(ax_file *file, unsigned long cmd, void *karg);
/* New name for an existing non-directory in the same filesystem.  -AX_EXDEV across
 * superblocks, -AX_EPERM for a directory, -AX_EEXIST if name exists, -AX_EROFS on read only. */
int     ax_vfs_link(ax_dentry *dir, const char *name, ax_inode *target, ax_dentry **out);
/* chmod/chown/utimes/truncate in one call.  AX_ATTR_SIZE runs the truncate op first;
 * -AX_EROFS on a read only mount; -AX_EINVAL for an empty or unknown mask or a mode
 * with bits above 07777.  Permission policy (who may chmod) is the caller's job (W09). */
int     ax_vfs_setattr(ax_inode *ino, const ax_setattr *attr);
int     ax_vfs_stat(ax_inode *ino, ax_vfs_stat_t *out);   /* fills VFS fields (dev) then calls fs */

/* ---- open files and the fd table --------------------------------------------------- */
/* Open flags AX_O_RDONLY/WRONLY/RDWR/CREAT/EXCL/TRUNC/APPEND/NONBLOCK/DIRECTORY/CLOEXEC are the
 * Linux values from <ax/abi_types.h>.  Only the access-mode mask is VFS private: */
#define AX_VFS_O_ACCMODE 0x3u
/* ax_fd_open honours AX_O_CLOEXEC by marking the new descriptor close-on-exec. */

#ifndef AX_SEEK_SET
#define AX_SEEK_SET 0
#define AX_SEEK_CUR 1
#define AX_SEEK_END 2
#endif

struct ax_file {                        /* an open file description; shared by dup */
    ax_dentry *dentry;                  /* holds a reference; its inode is the target */
    uint64_t   offset;                  /* byte offset, or readdir cookie for directories */
    uint32_t   flags;                   /* AX_O_* */
    uint32_t   refcount;
};

typedef struct ax_fdtable {
    ax_file *slot[AX_FD_MAX];
    uint8_t  cloexec[AX_FD_MAX];
    uint64_t owner;                     /* id of the owning process; see ax_fdtable_set_owner */
} ax_fdtable;

/* Global notifier for things that must react to descriptors closing (file lock manager).
 * close(): runs on every descriptor close (ax_fd_close, dup2 replacing a descriptor,
 *   ax_fd_close_on_exec, each descriptor in ax_fdtable_free and ax_fd_exit) BEFORE the open
 *   file is freed, so f->dentry->inode is still valid.  last is 1 when that close dropped
 *   the final reference to the open file description (every dup and fork copy is gone).
 * exit(): called once by ax_fd_exit(), after all its close() calls.
 * owner is the table's id (ax_fdtable_set_owner), 0 if never set.  The hooks run in the
 * caller's context and must not call back into the same fdtable.  A NULL pointer clears. */
typedef struct ax_file_hooks {
    void (*close)(void *ctx, uint64_t owner, ax_file *f, int last);
    void (*exit)(void *ctx, uint64_t owner);
    void *ctx;
} ax_file_hooks;
int  ax_vfs_set_file_hooks(const ax_file_hooks *hooks);   /* copies *hooks */
void ax_fdtable_set_owner(ax_fdtable *t, uint64_t owner); /* the process layer sets this; a clone starts at 0 */
uint64_t ax_fdtable_owner(const ax_fdtable *t);
void ax_fd_exit(ax_fdtable *t);                           /* process exit: close everything, then hooks->exit */

ax_fdtable *ax_fdtable_new(void);
void        ax_fdtable_free(ax_fdtable *t);          /* closes everything */
ax_fdtable *ax_fdtable_clone(const ax_fdtable *t);   /* fork: shares ax_file objects */

/* Open file descriptions held without a descriptor (SCM_RIGHTS in flight, a socket's queued rights).
 * Every holder owns one reference on the ax_file: each descriptor slot (open, dup, dup2, clone, install) and each
 * ax_file_get.  ax_file_get returns f (NULL stays NULL).  ax_file_put drops one reference; the put that takes
 * it to zero is the "last close": the close hook runs ONCE with last=1 and owner 0 (no process: there is no
 * descriptor table behind a bare reference), then the dentry/inode references are released exactly as at the last
 * ax_fd_close.  Puts that do not reach zero run no hook.  A descriptor close while a bare reference exists is
 * "not last" (hook last=0): flock-style state stays until the final put.  Underflow is a panic, like inodes.
 * Not thread safe today (refcount is a plain int, see docs/fs/VFS-CONTEXT.md); atomic on SMP.
 * ax_fd_install_file puts f into the lowest free slot of t with its own reference (the caller keeps and
 * later puts its own): -AX_EINVAL for NULL, -AX_EMFILE when t is full (no reference taken, nothing changes).
 * cloexec nonzero sets close-on-exec on that descriptor only. */
ax_file *ax_file_get(ax_file *f);
void     ax_file_put(ax_file *f);
int      ax_fd_install_file(ax_fdtable *t, ax_file *f, int cloexec);

/* Open an already resolved dentry (path walk resolves the string; permission checks are
 * done by the caller before this).  O_CREAT/O_EXCL are the path layer's job; here
 * O_TRUNC and O_DIRECTORY are honoured.  Returns the lowest free fd >= 0, or -AX_E*. */
int     ax_fd_open(ax_fdtable *t, ax_dentry *d, uint32_t flags);
/* Open name inside dir with O_CREAT/O_EXCL/O_TRUNC semantics (mode used only when created):
 *   exists  + O_CREAT|O_EXCL -> -AX_EEXIST;  exists -> open it (O_TRUNC honoured)
 *   missing + O_CREAT        -> create then open;  missing otherwise -> -AX_ENOENT
 * Single component only; path walk (W02) resolves the directory part. */
int     ax_fd_open_in(ax_fdtable *t, ax_dentry *dir, const char *name, uint32_t flags, uint32_t mode);
int     ax_fd_close(ax_fdtable *t, int fd);
int     ax_fd_dup(ax_fdtable *t, int fd);            /* lowest free fd */
int     ax_fd_dup2(ax_fdtable *t, int fd, int newfd);
int64_t ax_fd_read(ax_fdtable *t, int fd, void *buf, size_t n);
int64_t ax_fd_write(ax_fdtable *t, int fd, const void *buf, size_t n);
int64_t ax_fd_seek(ax_fdtable *t, int fd, int64_t off, int whence);   /* dirs: only (0, SEEK_SET) = rewinddir; FIFOs, pipes and sockets: -ESPIPE */
/* Positional I/O: never touch the shared file offset.  pwrite ignores O_APPEND and always
 * writes at the given offset (Axiovarn's defined behaviour). */
int64_t ax_fd_pread(ax_fdtable *t, int fd, void *buf, size_t n, uint64_t off);
int64_t ax_fd_pwrite(ax_fdtable *t, int fd, const void *buf, size_t n, uint64_t off);
/* F_GETFL / F_SETFL: only AX_O_APPEND and AX_O_NONBLOCK can change; the access mode never. */
int     ax_fd_get_flags(const ax_fdtable *t, int fd);                  /* flags or -AX_EBADF */
int     ax_fd_set_flags(ax_fdtable *t, int fd, uint32_t flags);
int     ax_fd_set_cloexec(ax_fdtable *t, int fd, int on);
int     ax_fd_get_cloexec(const ax_fdtable *t, int fd);               /* 0/1 or -AX_EBADF */
void    ax_fd_close_on_exec(ax_fdtable *t);                           /* exec: close flagged fds */
int     ax_fd_ioctl(ax_fdtable *t, int fd, unsigned long cmd, void *karg);   /* -AX_EBADF, else ax_vfs_ioctl */
int     ax_fd_getdents(ax_fdtable *t, int fd, ax_dirent *out);   /* 1 entry, 0 at end */
int     ax_fd_fstat(ax_fdtable *t, int fd, ax_vfs_stat_t *out);
ax_file *ax_fd_get(ax_fdtable *t, int fd);           /* borrowed pointer, NULL if bad fd */
ax_file *ax_fd_get_ref(ax_fdtable *t, int fd);       /* lookup + ax_file_get in one step: a counted reference (release with
                                                      * ax_file_put) that survives a close of fd; NULL if bad fd */

/* ======================================================================================
 * LOCKING PLAN (design note, NOT implemented: the code is single threaded today)
 *
 * Goal: the kernel port is mechanical.  Add the locks below, take them in the stated
 * order, and nothing else in the filesystems' own logic changes.  Lock types are kernel
 * primitives (L06): "spin" = non-sleeping, "mutex"/"rwlock" = may sleep.
 *
 * Lock                 Type    Protects
 * -------------------  ------  --------------------------------------------------------
 * fs_list_lock         rwlock  the fs type registry (ax_vfs_register_fs / find)
 * mount_lock           rwlock  mount list, root mount, ax_mount fields, dentry->mount,
 *                              covering relation (ax_vfs_mounted_root).  Read for walks,
 *                              write for mount/umount.
 * sb->umount_lock      rwlock  an ax_super stays alive while any operation on it runs.
 *                              Every op takes it for read; umount takes it for write
 *                              after unhooking the mount from mount_lock.
 * dcache_lock          spin    all dentry trees: children/next_sibling links, flags,
 *                              refcount changes that may free.  Start with ONE global
 *                              lock; shard per parent later (child list under the parent's
 *                              lock, parent before child) only if profiling asks for it.
 * inode->lock          mutex   mode, uid, gid, size, times, nlink and fs-private state of
 *                              one inode.  For a directory it is also the namespace lock:
 *                              held across lookup-miss + create, unlink, rmdir, link and
 *                              both sides of rename.
 * file->lock           mutex   ax_file.offset and flags (read/write/seek/getdents
 *                              take it, so dup'd descriptors share one offset safely).
 * fdtable->lock        spin    slot[] and cloexec[].  Held only to copy a pointer and take
 *                              a file reference; NEVER across I/O.
 * (atomic)             -       inode->refcount, dentry->refcount, file->refcount.
 *
 * Order (outer to inner); acquiring against it is a bug:
 *   fs_list_lock > mount_lock > sb->umount_lock > dcache_lock (spin, leaf-ish)
 *   > parent directory inode lock > child inode lock > filesystem internal locks
 *   > buffer cache lock > block device lock.
 * Two inodes at the same level (rename, link): same superblock only (the VFS already
 * returns -AX_EXDEV otherwise); lock the directory that is an ancestor first, otherwise
 * lower inode address first.  Lock a directory before its children, never the reverse.
 *
 * Rules
 *  1. Never hold a spin lock (dcache_lock, fdtable->lock) across anything that can
 *     sleep or do I/O: fs ops, ax_alloc, ax_log.  Take a reference, drop the spin
 *     lock, then call out.
 *  2. ops->release and ops->unmount run with NO VFS lock held on the object being
 *     freed (the refcount hit zero, so nobody else can reach it).
 *  3. Filesystem ops are called with the target inode's lock held (the directory for
 *     lookup/create/unlink/..., the file for read/write/truncate/setattr).  A filesystem
 *     may rely on that and takes only its own internal locks (allocator, FAT, journal).
 *  4. The dentry cache is advisory: after dropping dcache_lock a cached dentry may be
 *     invalidated; callers hold a reference, which keeps the memory valid, and re-check
 *     dentry->inode against NULL (negative) under the directory lock before trusting it.
 *  5. umount: take mount_lock (write), fail -AX_EBUSY if the mount is referenced, unhook
 *     it, drop mount_lock, then take sb->umount_lock (write) so in-flight ops drain,
 *     then prune the dcache and call ops->unmount.
 *  6. The hooks in ax/alloc.h, ax/log.h and ax/time_now.h must be callable from any context
 *     the VFS runs in; ax_alloc may sleep, so it is not called under a spin lock.
 * ====================================================================================== */

#ifdef __cplusplus
}
#endif
/* ---- REGISTRY of fixed (internal) superblock device ids: keep every one HERE, unique ----
 * Mounted superblocks get sb->dev = 1, 2, 3, ... from the VFS counter (mount.c next_dev; ax_vfs_mount_set_devno may
 * override it with a driver or user number). tmpfs, overlay and iso9660 take theirs from that counter and use no fixed id.
 * Internal superblocks that are never mounted use four ASCII letters in the high word and 0 in the low word, so
 * they cannot collide with the counter:
 *   0x7069706500000000  "pipe"  pipefs anonymous sb (pipefs.c)
 *   0x736f636b00000000  "sock"  sockfs (L10, reserved)
 * Add a row here before using a new value. */
#endif /* AXFS_VFS_H */
