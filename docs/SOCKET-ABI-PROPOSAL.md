# Socket ABI proposal (T033, stage 1)

Status: PROPOSAL from L10-W04 to L05 and L05-W10. Nothing here is applied. Nothing under `kernel/include/` was edited. Written against main `cc7178f8`, re-checked on `63a3c41a`.
Scope: AF_UNIX / AF_LOCAL only, Linux x86-64 values. `userspace/tests/syscall-compat/socket/check-socket-abi.sh` extracts the header block below straight from this file and compares it with the host headers `[HOST-TOOL]`.
That check proves the numbers and layouts equal the host's Linux x86-64 ones. It does not prove any kernel behaviour, and no socket handler exists yet.

## What was checked on main

- `kernel/include/ax/syscall.h`: no `X(...)` entry uses a number in 41 to 55 or 288, and no socket name is present. Unknown numbers stay `-ENOSYS` until a handler registers.
- `ax_iovec` already exists in `abi_types.h` (16 bytes, `iov_base`, `iov_len`). It is reused, not redefined.
- Errnos already present in `syscall.h`, none to add: `AX_ENOTSOCK` 88, `AX_EMSGSIZE` 90, `AX_EPROTONOSUPPORT` 93, `AX_EAFNOSUPPORT` 97, `AX_ENOTCONN` 107, `AX_EPIPE` 32. `AX_ETOOMANYREFS` 109 (the kernel returns it when too many fds are in flight in SCM_RIGHTS) is also already on main (`syscall.h:391`), so it is listed here for completeness and is NOT an addition to main. Also present and likely needed: `AX_EDESTADDRREQ` 89, `AX_EPROTOTYPE` 91, `AX_ENOPROTOOPT` 92, `AX_EOPNOTSUPP` 95, `AX_EADDRINUSE` 98, `AX_ENOBUFS` 105, `AX_EISCONN` 106, `AX_ECONNREFUSED` 111, `AX_EINPROGRESS` 115. The script checks every one against the host `<errno.h>`.
- `AX_O_NONBLOCK` (04000) and `AX_O_CLOEXEC` (02000000) exist, so `AX_SOCK_NONBLOCK`/`AX_SOCK_CLOEXEC` are defined from them.

The errnos, with their Linux values, as the script reads them (each must equal the host `<errno.h>` and be absent from main or present with the same value):

```c ax-socket-errno
#define AX_EPIPE 32
#define AX_ENOTSOCK 88
#define AX_EDESTADDRREQ 89
#define AX_EMSGSIZE 90
#define AX_EPROTOTYPE 91
#define AX_ENOPROTOOPT 92
#define AX_EPROTONOSUPPORT 93
#define AX_EOPNOTSUPP 95
#define AX_EAFNOSUPPORT 97
#define AX_EADDRINUSE 98
#define AX_ENOBUFS 105
#define AX_EISCONN 106
#define AX_ENOTCONN 107
#define AX_ETOOMANYREFS 109
#define AX_ECONNREFUSED 111
#define AX_EINPROGRESS 115
```

## Part 1: syscall table entries (add to `AX_LINUX_SYSCALLS` in syscall.h)

Names and numbers are Linux x86-64. The script checks each against the host `SYS_*` and against main's table.

```c ax-socket-syscalls
#define AX_SOCKET_SYSCALLS(X) \
    X(socket, 41) \
    X(connect, 42) \
    X(accept, 43) \
    X(sendto, 44) \
    X(recvfrom, 45) \
    X(sendmsg, 46) \
    X(recvmsg, 47) \
    X(shutdown, 48) \
    X(bind, 49) \
    X(listen, 50) \
    X(getsockname, 51) \
    X(getpeername, 52) \
    X(socketpair, 53) \
    X(setsockopt, 54) \
    X(getsockopt, 55) \
    X(accept4, 288)
```

`shutdown` already has an ops slot (`ops->shutdown(int how, int status)`) that is the machine power-off hook used by reboot. The socket `shutdown(2)` needs a different slot name, see Part 3.
Not proposed for stage 1: `recvmmsg` 299, `sendmmsg` 307, `sendfile` 40. They stay `-ENOSYS`.

## Part 2: constants and layouts (append to `abi_types.h`)

The block is plain C that needs only what `abi_types.h` already has (`<stdint.h>`, `ax_iovec`, `AX_O_*`). It uses `__builtin_offsetof` so no `<stddef.h>` is needed. Every `#define AX_x` whose host name is `x` is compared by value; the exceptions are listed under "Checks".

```c ax-socket-abi
/* ---- Sockets, stage 1 (AF_UNIX only). Linux x86-64 values. PROPOSAL, see docs/SOCKET-ABI-PROPOSAL.md ---- */
typedef uint32_t ax_socklen_t;
typedef uint16_t ax_sa_family_t;

#define AX_AF_UNSPEC 0
#define AX_AF_UNIX 1
#define AX_AF_LOCAL 1

#define AX_SOCK_STREAM 1
#define AX_SOCK_DGRAM 2
#define AX_SOCK_SEQPACKET 5
#define AX_SOCK_NONBLOCK AX_O_NONBLOCK
#define AX_SOCK_CLOEXEC AX_O_CLOEXEC
#define AX_SOCK_TYPE_MASK 0xf   /* low bits of the type argument; the rest is AX_SOCK_NONBLOCK|AX_SOCK_CLOEXEC */

#define AX_SOL_SOCKET 1

#define AX_SO_DEBUG 1
#define AX_SO_REUSEADDR 2
#define AX_SO_TYPE 3
#define AX_SO_ERROR 4
#define AX_SO_DONTROUTE 5
#define AX_SO_BROADCAST 6
#define AX_SO_SNDBUF 7
#define AX_SO_RCVBUF 8
#define AX_SO_KEEPALIVE 9
#define AX_SO_OOBINLINE 10
#define AX_SO_LINGER 13
#define AX_SO_REUSEPORT 15
#define AX_SO_PASSCRED 16
#define AX_SO_PEERCRED 17
#define AX_SO_RCVLOWAT 18
#define AX_SO_SNDLOWAT 19
#define AX_SO_RCVTIMEO 20   /* argument is struct ax_timeval (16 bytes), the SO_RCVTIMEO_OLD form */
#define AX_SO_SNDTIMEO 21   /* same */
#define AX_SO_ACCEPTCONN 30
#define AX_SO_SNDBUFFORCE 32
#define AX_SO_RCVBUFFORCE 33
#define AX_SO_PROTOCOL 38
#define AX_SO_DOMAIN 39

#define AX_SCM_RIGHTS 1
#define AX_SCM_CREDENTIALS 2

#define AX_MSG_OOB 0x1
#define AX_MSG_PEEK 0x2
#define AX_MSG_DONTROUTE 0x4
#define AX_MSG_CTRUNC 0x8
#define AX_MSG_TRUNC 0x20
#define AX_MSG_DONTWAIT 0x40
#define AX_MSG_EOR 0x80
#define AX_MSG_WAITALL 0x100
#define AX_MSG_ERRQUEUE 0x2000
#define AX_MSG_NOSIGNAL 0x4000
#define AX_MSG_CMSG_CLOEXEC 0x40000000

#define AX_SHUT_RD 0
#define AX_SHUT_WR 1
#define AX_SHUT_RDWR 2

/* Generic address header, 16 bytes. */
struct ax_sockaddr {
    ax_sa_family_t sa_family;
    char sa_data[14];
};

/* AF_UNIX address, 110 bytes. Pathname sockets: NUL terminated sun_path. Abstract sockets start with a NUL byte
 * and have no terminator; addrlen says how much of sun_path counts. */
#define AX_UNIX_PATH_MAX 108
struct ax_sockaddr_un {
    ax_sa_family_t sun_family;
    char sun_path[AX_UNIX_PATH_MAX];
};

/* sendmsg/recvmsg header, 56 bytes (kernel x86-64 layout, with the 4 bytes of padding after msg_namelen). */
struct ax_msghdr {
    void *msg_name;
    int32_t msg_namelen;    /* SIGNED on purpose, see "msg_namelen typing" below. Not ax_socklen_t. */
    int32_t __pad0;
    struct ax_iovec *msg_iov;
    uint64_t msg_iovlen;
    void *msg_control;
    uint64_t msg_controllen;
    int32_t msg_flags;
    int32_t __pad1;
};

/* Control message header, 16 bytes, followed by cmsg data aligned to 8. */
struct ax_cmsghdr {
    uint64_t cmsg_len;      /* header plus unpadded data length */
    int32_t cmsg_level;
    int32_t cmsg_type;
};

/* SO_PEERCRED / SCM_CREDENTIALS payload, 12 bytes. */
struct ax_ucred {
    int32_t pid;
    uint32_t uid;
    uint32_t gid;
};

/* SO_LINGER payload, 8 bytes. */
struct ax_linger {
    int32_t l_onoff;
    int32_t l_linger;
};

#define AX_CMSG_ALIGN(len) (((uint64_t)(len) + sizeof(uint64_t) - 1) & ~(sizeof(uint64_t) - 1))
#define AX_CMSG_DATA(cmsg) ((unsigned char *)((struct ax_cmsghdr *)(cmsg) + 1))
#define AX_CMSG_SPACE(len) (AX_CMSG_ALIGN(sizeof(struct ax_cmsghdr)) + AX_CMSG_ALIGN(len))
#define AX_CMSG_LEN(len) (AX_CMSG_ALIGN(sizeof(struct ax_cmsghdr)) + (uint64_t)(len))
#define AX_CMSG_FIRSTHDR(mh) \
    ((mh)->msg_controllen >= sizeof(struct ax_cmsghdr) ? (struct ax_cmsghdr *)(mh)->msg_control : (struct ax_cmsghdr *)0)
/* Same bounds logic as glibc's __cmsg_nxthdr. A function so the arguments are evaluated once. */
static inline struct ax_cmsghdr *ax_cmsg_nxthdr(const struct ax_msghdr *mh, struct ax_cmsghdr *cm)
{
    unsigned char *end = (unsigned char *)mh->msg_control + mh->msg_controllen;
    if (cm->cmsg_len < sizeof(struct ax_cmsghdr))
        return (struct ax_cmsghdr *)0;
    cm = (struct ax_cmsghdr *)((unsigned char *)cm + AX_CMSG_ALIGN(cm->cmsg_len));
    if ((unsigned char *)(cm + 1) > end || (unsigned char *)cm + AX_CMSG_ALIGN(cm->cmsg_len) > end)
        return (struct ax_cmsghdr *)0;
    return cm;
}
#define AX_CMSG_NXTHDR(mh, cm) ax_cmsg_nxthdr((mh), (cm))

_Static_assert(sizeof(struct ax_sockaddr) == 16, "ax_sockaddr size");
_Static_assert(sizeof(struct ax_sockaddr_un) == 110, "ax_sockaddr_un size");
_Static_assert(__builtin_offsetof(struct ax_sockaddr_un, sun_path) == 2, "sun_path offset");
_Static_assert(sizeof(struct ax_msghdr) == 56, "ax_msghdr size");
_Static_assert((__typeof__(((struct ax_msghdr *)0)->msg_namelen))-1 < 0, "msg_namelen is signed");
_Static_assert(__builtin_offsetof(struct ax_msghdr, msg_namelen) == 8, "msg_namelen offset");
_Static_assert(__builtin_offsetof(struct ax_msghdr, msg_iov) == 16, "msg_iov offset");
_Static_assert(__builtin_offsetof(struct ax_msghdr, msg_iovlen) == 24, "msg_iovlen offset");
_Static_assert(__builtin_offsetof(struct ax_msghdr, msg_control) == 32, "msg_control offset");
_Static_assert(__builtin_offsetof(struct ax_msghdr, msg_controllen) == 40, "msg_controllen offset");
_Static_assert(__builtin_offsetof(struct ax_msghdr, msg_flags) == 48, "msg_flags offset");
_Static_assert(sizeof(struct ax_iovec) == 16, "ax_iovec size");
_Static_assert(__builtin_offsetof(struct ax_iovec, iov_len) == 8, "iov_len offset");
_Static_assert(sizeof(struct ax_cmsghdr) == 16, "ax_cmsghdr size");
_Static_assert(__builtin_offsetof(struct ax_cmsghdr, cmsg_level) == 8, "cmsg_level offset");
_Static_assert(__builtin_offsetof(struct ax_cmsghdr, cmsg_type) == 12, "cmsg_type offset");
_Static_assert(sizeof(struct ax_ucred) == 12, "ax_ucred size");
_Static_assert(__builtin_offsetof(struct ax_ucred, uid) == 4 && __builtin_offsetof(struct ax_ucred, gid) == 8, "ax_ucred offsets");
_Static_assert(sizeof(struct ax_linger) == 8, "ax_linger size");
```

msg_namelen typing (amendment requested by L10 after L05-W10's review):
- Linux treats `msg_namelen` in `sendmsg`/`recvmsg` as a signed `int` (kernel `struct user_msghdr`), while glibc declares it `socklen_t`. The layout is the same either way: 4 bytes at offset 8, `sizeof(struct msghdr)` 56. Host: `sendmsg` with `msg_namelen` 0xFFFFFFFF (int -1) and 0x80000000 (INT_MIN) both fail with `EINVAL` (probed by W04 on this host, Linux 7.2.15, AF_UNIX datagram socket).
- Proposal: type the field `int32_t msg_namelen` in `ax_msghdr` (done in the block above, still 56 bytes, offset 8, still passes the glibc size/offset comparison). Keep `ax_socklen_t` (uint32) for the `addrlen` arguments of `bind`/`connect`/`accept`/`getsockname`/`getpeername`, where Linux passes a pointer to an unsigned `socklen_t` or a plain length argument validated by `move_addr_to_kernel`.
- The glue must reject `msg_namelen < 0` with `-EINVAL` before any use. It must also bound the name: Linux caps it at `sizeof(struct sockaddr_storage)` (128) and the generic path returns `EINVAL` above that. W04 could NOT isolate the 128 cap on this host: with an AF_UNIX socket a name longer than 110 bytes (`sizeof(struct sockaddr_un)`) already fails with `EINVAL` from the AF_UNIX address check (129 and 128 both returned `EINVAL`, 110 reached path lookup and returned `ENOENT`). So for stage 1 any length above 110 is `EINVAL` anyway, and the 128 limit is the generic rule that only matters once other address families exist. L05-W10's own probe is the source for the 128 statement in the request, not this one.
- On `recvmsg` the backend writes the real name length back into `msg_namelen`. It may be larger than the buffer the caller offered (name truncated), as in Linux, so the field stays a plain signed 32 bit value.

Notes for the applier:
- `AX_SOCK_TYPE_MASK` is the kernel's `SOCK_TYPE_MASK` from `linux/net.h`. The dispatcher should split `type` into `type & AX_SOCK_TYPE_MASK` and the flags `type & ~AX_SOCK_TYPE_MASK`, and reject flags other than `AX_SOCK_NONBLOCK|AX_SOCK_CLOEXEC` with `-EINVAL`.
- `AX_CMSG_NXTHDR` is an inline function, not a pure macro. If L05 wants no functions in `abi_types.h`, move it to a separate header.
- Pointer and length fields are 64 bit in `ax_msghdr`. The dispatcher copies the 56 bytes in, validates `msg_iovlen` (Linux: `EMSGSIZE` above `UIO_MAXIOV` 1024), and copies the name, iovecs and control buffer separately.

## Part 3: proposed ops slots (style of `syscall_dispatch.h` ~line 241)

Recommendation: ONE grouped struct, pointed to from `ax_syscall_ops_t` by a single new member, so the socket layer can land as one unit and stage 2 can add slots without touching the 40 odd flat slots. W01 is settling the cut, so this is a proposal only. If the cut is per syscall, each `sock->X` below becomes a flat `ops->sock_X`.

```c
/* Socket backend (T033). NULL ops->sock, or a NULL slot, = -ENOSYS. The dispatcher has already:
 * copied the user structs in (EFAULT), split and checked the type flags, bounded msg_iovlen and the control length,
 * and passes kernel pointers. Slots return a value >= 0 or -errno; a result below -4095 is a backend bug -> -EINVAL. */
typedef struct ax_socket_ops {
    int64_t (*socket)(int domain, int type, int protocol, uint64_t flags);   /* returns the new fd */
    int64_t (*socketpair)(int domain, int type, int protocol, uint64_t flags, int kfds[2]); /* dispatcher copies kfds out; on fault closes both via ops->fd_close */
    int64_t (*bind)(int64_t fd, const struct ax_sockaddr *kaddr, ax_socklen_t len);
    int64_t (*listen)(int64_t fd, int backlog);
    int64_t (*connect)(int64_t fd, const struct ax_sockaddr *kaddr, ax_socklen_t len);
    /* accept/accept4: returns the new fd. kaddr has room for *klen bytes; the backend writes the peer address and sets *klen to the
     * full address length (may exceed the room, as in Linux). The dispatcher copies address and length out. kaddr NULL = caller wants none. */
    int64_t (*accept)(int64_t fd, struct ax_sockaddr *kaddr, ax_socklen_t *klen, uint64_t flags);
    int64_t (*getsockname)(int64_t fd, struct ax_sockaddr *kaddr, ax_socklen_t *klen);
    int64_t (*getpeername)(int64_t fd, struct ax_sockaddr *kaddr, ax_socklen_t *klen);
    /* sendto/recvfrom are expressed by the dispatcher as one-iovec sendmsg/recvmsg, so the backend has two data slots only.
     * kmsg holds kernel copies: msg_name/msg_control point at kernel buffers, msg_iov points at the user iovec array already
     * copied into the kernel (iov_base values stay user pointers; the backend moves data with ax_copy_{to,from}_user). flags = AX_MSG_*. */
    int64_t (*sendmsg)(int64_t fd, struct ax_msghdr *kmsg, uint32_t flags);
    int64_t (*recvmsg)(int64_t fd, struct ax_msghdr *kmsg, uint32_t flags);   /* backend sets kmsg->msg_flags, msg_namelen, msg_controllen */
    int64_t (*sock_shutdown)(int64_t fd, int how);                            /* how already checked to be AX_SHUT_RD..RDWR */
    int64_t (*setsockopt)(int64_t fd, int level, int optname, const void *koptval, ax_socklen_t optlen);
    int64_t (*getsockopt)(int64_t fd, int level, int optname, void *koptval, ax_socklen_t *koptlen);
} ax_socket_ops_t;
/* In ax_syscall_ops_t: */
const ax_socket_ops_t *sock;
```

Slot name `sock_shutdown` avoids the clash with the existing `ops->shutdown(int how, int status)` power slot.
Open question for L05: SCM_RIGHTS needs the backend to translate fds to open file references while copying the control buffer. That is VFS and fd table work (W11/L07), not a dispatcher job, so `sendmsg`/`recvmsg` receive the control bytes unparsed and own that step.

## Part 4: two more clone flags (request from L10 for L05)

main's `abi_types.h` has `AX_CLONE_VM/FS/FILES/SIGHAND/THREAD/SETTLS/PARENT_SETTID/CHILD_CLEARTID/CHILD_SETTID` and neither of these. This part is not about sockets. It only adds the two constants, with Linux values. Which combinations the clone handler accepts stays the handler's decision.

```c ax-clone-abi
#define AX_CLONE_SYSVSEM 0x00040000
#define AX_CLONE_DETACHED 0x00400000   /* obsolete in Linux (ignored since 2.6.2), still part of the flag word */
```

The script compares both with `CLONE_SYSVSEM` and `CLONE_DETACHED` from `<linux/sched.h>`, and, per name, either requires that main's `abi_types.h` value (if it already defines the name, as it does now) equals both the host value and the value above, or (if main does not define it) checks the value above against the host.

## Checks

`bash userspace/tests/syscall-compat/socket/check-socket-abi.sh` runs, all labelled `[HOST-TOOL]`:
1. Syscall numbers: each `X(name, nr)` above equals the host `SYS_name`, and neither name nor number is in main's `syscall.h` table.
2. Every `#define AX_NAME` constant above is compared by value to the host `NAME` with a `_Static_assert` (no `#ifdef` guard, so a name the host lacks is a build error). Exceptions: `AX_SOCK_TYPE_MASK` (0xf) is NOT host verified, because it is kernel internal and no host header has it. It is only checked for consistency (the three types fit under it, the two flags do not overlap it, `SOCK_PACKET` fits). Its value comes from the Linux kernel source `include/linux/net.h`, from memory, not from a file I could read here. `AX_UNIX_PATH_MAX` is compared with `sizeof(((struct sockaddr_un *)0)->sun_path)`.
3. The `ax-socket-errno` block: each value equals the host `<errno.h>` value, and equals main's `syscall.h` value where main defines it. `AX_ETOOMANYREFS` is in the block.
4. `sizeof` and `offsetof` of each struct against the host `struct sockaddr`, `sockaddr_un`, `msghdr`, `cmsghdr`, `ucred`, `linger`.
5. A host program that compiles and runs the `AX_CMSG_*` macros and the glibc `CMSG_*` ones over lengths 0 to 64 and a two message buffer, and compares the results.
5b. The two clone flags of Part 4 against `<linux/sched.h>`.
6. `--negative`: copies the extracted text, applies each of 12 separate mutations (constants, an errno, a syscall number, struct sizes, the msg_namelen signedness, the clone flags) and requires every one to be rejected.

Everything is compile-only (`-fsyntax-only`, static asserts) EXCEPT check 5, which builds and runs one small host program (`cmsg`) that walks a 256 byte buffer. It calls `prctl(PR_SET_DUMPABLE, 0)` first so a crash could not produce a core dump, raises no signals and uses no sanitizers.

Scratch space: the script uses `$AXT_CACHE` (default `${XDG_CACHE_HOME:-$HOME/.cache}/axiovarn/syscall-compat`, set by `framework/common.sh`), never `/tmp`. It creates its own private `mktemp -d` subdirectory there and its trap removes only that subdirectory, and refuses to run unless the directory is under `$AXT_CACHE`. Other files in a caller supplied `AXT_CACHE` are never touched.
