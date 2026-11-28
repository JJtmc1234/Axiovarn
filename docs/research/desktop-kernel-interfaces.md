<!-- SPDX-License-Identifier: MIT -->
# Kernel interfaces a Wayland desktop needs from Axiovarn

T018 part, by L15-W02, 2026-11-28. Research notes only, no kernel code, nothing here ran on Axiovarn.

## How claims are labeled
- **[S] sourced**: stated by a file I read on the host (listed under Sources).
- **[T] tested on host**: I ran a command on Mother (Arch Linux) and read its output. This proves what a library *imports*, not that Axiovarn can serve it.
- **[I] inferred**: my reasoning. Not verified. The Linux kernel source and the man-pages package were not available on this host and I did not fetch them, so Linux *behavior* (as opposed to headers and imports) is mostly [I].

## Sources (all read 2026-11-28, local host)
| Id | What | Version |
|---|---|---|
| H1 | Linux uapi headers `/usr/include/{drm/*.h,linux/dma-buf.h,linux/memfd.h,linux/input.h,linux/sync_file.h,linux/udmabuf.h,asm-generic/socket.h}` | linux-api-headers 7.3-1, libdrm 2.4.134-1 |
| H2 | `/usr/share/wayland/wayland.xml` (protocol text) | wayland 1.26.0-1 |
| H3 | `/usr/share/wayland-protocols/{stable,unstable}` directory listing (xdg-shell, linux-dmabuf, presentation-time, ...) | wayland-protocols 1.49-1 |
| H4 | `nm -D --undefined-only` on the shared libraries: libwayland-server/-client, libdrm, libinput, libevdev, libudev, libseat, libpipewire-0.3, spa-support, spa-alsa, Xwayland, libgbm | wayland 1.26.0, libinput 1.32.0, libevdev 1.14.0, systemd-libs 262.1, pipewire 1:1.6.9, xorg-xwayland 24.1.14, mesa 1:26.2.5 |
| A1 | `docs/SYSCALL-ABI.md` and `kernel/include/ax/syscall.h` (105 Linux-numbered calls) | main at merge, 2026-11-28 |
| A2 | `docs/ARCHITECTURE.md`, `docs/PHILOSOPHY.md`, `TODO.md` | main at merge |

Not available on host: syscall man pages, `weston`, `sway`. `libseat.so.1` is present, owned by seatd 0.9.3-1 per `pacman -Qo`; an earlier draft wrongly said it was missing. No web fetches were made. Upstream URLs to read next (not read): https://wayland.freedesktop.org/docs/html/ , https://docs.kernel.org/gpu/drm-uapi.html , https://docs.kernel.org/driver-api/dma-buf.html , https://docs.kernel.org/input/input.html .

## What the host evidence says (H4, [T])
- **libwayland-server** imports: socket, bind, listen, accept/accept4, sendmsg, recvmsg, epoll_create1/ctl/wait, eventfd, timerfd_create/settime, signalfd, mmap, fcntl, flock, getsockopt (peer credentials), open_memstream.
- **libwayland-client**: socket, connect, sendmsg, recvmsg, ppoll, fcntl.
- **libdrm**: ioctl, mmap, open, opendir/readdir, readlink, stat.
- **libinput**: epoll, timerfd, read, plus libudev for device discovery and hotplug.
- **libevdev**: open, ioctl, read, poll.
- **libudev**: netlink-style socket use (socket, bind, recvmsg, setsockopt), inotify, statx, ppoll, signalfd. [T for imports; "netlink" is [I] from the udev_monitor_new_from_netlink symbol seen in libinput.]
- **libpipewire / spa-support / spa-alsa**: memfd_create, mmap, mlock, prctl, epoll, eventfd, timerfd, signalfd, inotify, many ALSA calls (ioctl on /dev/snd).
- **Xwayland**: drmSyncobj*, memfd_create, posix_fallocate, eventfd, epoll, recvmsg/sendmsg.

## Interfaces, with dependents and tasks

Task refs: T005 pmm and page tables, T007 console, T008 scheduler/ELF, T009 VFS, T010 musl and shell, T020 RNG, T021 tty, T022 PCI, T023 DMA, T025 signals. No task exists today for sockets, epoll, DRM, input or device events (see Gaps).

### Stage 1: userspace primitives the compositor and clients need before any graphics
| Interface | What it is | Depends on it | Axiovarn today (A1) | Tasks |
|---|---|---|---|---|
| **AF_UNIX stream sockets** (socket, bind, listen, accept4, connect, socketpair) | Local IPC. socketpair is not needed by the Wayland libs, only by libwayland's test suite: the shipped libwayland-server/client import no socketpair [T, my nm check]; in the source it appears only in src/wayland-os.c (wl_os_socketpair_cloexec), called only from tests/ [sourced: L15-W15 via L15, not re-checked by me]. libseat does import socketpair [T]. The Wayland wire protocol runs over one. [S H2 text, T H4] | every client and compositor; seatd; PipeWire | **Absent.** No socket syscall in the subset. | none (new) |
| **SCM_RIGHTS fd passing** (sendmsg/recvmsg with ancillary data) | Sends open fds over a unix socket. Wayland uses `type="fd"` args for shm pools, keymaps, dmabuf planes, data transfer. [S H2: wl_shm pool fd, keymap fd] | wl_shm, keyboard keymap, linux-dmabuf, clipboard | **Absent** | none; needs fd table from T009/T008 |
| **Peer credentials** (SO_PEERCRED, value 17 [S H1]) | Lets the compositor learn the client's pid/uid. [T: getsockopt imported by libwayland-server] | security checks, portal-like policies | Absent | none |
| **epoll** (create1, ctl, pwait) | Event loop. Every library above imports it. | libwayland-server, libinput, pipewire | **Absent.** Only poll and select are in the subset. poll works as a stopgap but pipewire and libwayland-server import epoll. | T009 (file ops must expose a poll hook) |
| **eventfd, timerfd, signalfd** | Wake-ups, timers, signals as fds. [T] | libwayland-server (all three), libinput (timerfd), pipewire | **Absent.** | T025 for signalfd; timer tick and monotonic clock from T006 |
| **ppoll / pselect6** | Poll with signal mask and timespec. [T: libwayland-client imports ppoll] | wayland-client | Absent (poll, select only) | T025 |
| **pipe2, dup3, fcntl (CLOEXEC, NONBLOCK), flock** | Plumbing. | everything | **Present** (A1) | T009 |
| **memfd_create + ftruncate + mmap(MAP_SHARED)** | Anonymous shared memory file. Flags MFD_CLOEXEC, MFD_ALLOW_SEALING [S H1 memfd.h]. wl_shm pools are an fd that both sides mmap. [S H2, T pipewire/Xwayland import memfd_create] | wl_shm, pipewire buffers, Xwayland | ftruncate, mmap present; **memfd_create absent**; sealing (F_ADD_SEALS) is a fcntl command not in the subset notes [I] | T005 (shared pages), T009 (a tmpfs-like anonymous inode) |
| **POSIX shm / tmpfs fallback** | `/dev/shm` plus open+ftruncate. libwayland falls back to files in XDG_RUNTIME_DIR. [I] | clients without memfd | works if tmpfs exists | T009 (tmpfs is in its scope) |
| **getrandom, clock_gettime CLOCK_MONOTONIC** | Seeds, timing. | all | present | T020 (random), T006 (timer tick behind the monotonic clock); T024 is only the RTC/wall clock |
| **D-Bus transport** (AF_UNIX plus credential passing, SO_PEERCRED or SCM_CREDENTIALS) | Session and system bus for portals, notifications, PipeWire session management. Named by L15-W04 [I in their note]. Kernel side is the same socket features as above; the exact credential mechanism D-Bus uses is [I], not checked. | portals, PipeWire/WirePlumber session | Absent | none |
| **XDG_RUNTIME_DIR (a per-user tmpfs dir)** | Where the wayland socket lives. [I] | login/seat setup | n/a | T009 |

### Stage 2: devices, seat and input
| Interface | What it is | Depends on it | Axiovarn today | Tasks |
|---|---|---|---|---|
| **Device nodes and `/dev`** (devtmpfs-like) | Files for card0, renderD128, event*, snd/*. Matches ARCHITECTURE "hardware exposed as files" [S A2]. | everything below | no `/dev` design seen | T009, T021 |
| **evdev input** (`/dev/input/event*`, struct input_event, EVIOCG* ioctls, EV_KEY/REL/ABS) | Keyboard, mouse, touch as a read()-able stream with ioctls for capabilities. Constants in H1 input.h. [S H1; T libevdev imports open/ioctl/read/poll] | libinput, compositor | Absent. ioctl is in the subset but no dispatch table is documented. | T007 (console keyboard is a first source), T021, T022 (USB/PS2 later) |
| **Device events and enumeration ("udev-like")** | Hotplug notification plus a way to list devices and properties (subsystem, devnode, seat). libinput and others call udev_enumerate/udev_monitor. [T H4] | libinput, compositor, PipeWire | Absent. Options: (a) sysfs-like files plus an inotify-like watch plus a small `libudev`-compatible shim, (b) a native event socket. | T009, T022; needs a design decision [I] |
| **inotify** | Watch files and directories for change. libudev and spa-alsa import it. [T] | udev, pipewire | Absent | T009 |
| **Seat/VT management** (seatd or logind equivalent, VT switch, fd handout) | Lets an unprivileged compositor open DRM and input fds. seatd passes fds over a unix socket. [T: seatd installed; libseat imports socketpair/sendmsg/recvmsg; mechanism details I] | compositor without root | Absent | T021 (VT/tty ioctls), sockets |
| **tty / VT ioctls** (KDSETMODE graphics, VT_SETMODE, KD_*) | Stops the text console from drawing over the compositor. [I] | compositor start-up | T021 in progress | T007, T021 |

### Stage 3: display
| Interface | What it is | Depends on it | Axiovarn today | Tasks |
|---|---|---|---|---|
| **DRM/KMS device** (`/dev/dri/card0`, `drm_version`, DRM_IOCTL_VERSION, GET_CAP) | Kernel graphics API. ioctl numbers in H1 drm.h. [S H1; T libdrm imports ioctl/mmap/open] | compositor, Xwayland, mesa | Absent | T022, T023 |
| **KMS modeset** (GETRESOURCES, GETCONNECTOR, GETCRTC/SETCRTC, GETENCODER, GETPLANE) | Pick mode and scanout. | compositor | Absent | T022 |
| **Dumb buffers** (DRM_CAP_DUMB_BUFFER=1, DRM_IOCTL_MODE_CREATE_DUMB, MAP_DUMB, mmap, ADDFB) [S H1] | CPU-rendered scanout memory, no GPU needed. The minimal path to a software-rendered Wayland desktop. | software renderer (pixman) compositors; first boot desktop | Absent. Needs physically contiguous or mapped memory. | T023 (DMA/contiguous), T005 |
| **Page flip and atomic commit** (DRM_IOCTL_MODE_PAGE_FLIP 0xB0, MODE_ATOMIC 0xBC, DRM_CLIENT_CAP_ATOMIC=3) [S H1] | Vsync-timed swap. Completion is an event read() from the DRM fd, so the fd must be pollable. [I for the read() event part] | compositors | Absent | T007 framebuffer (simple FB first), T022 |
| **Simple framebuffer fallback** (Limine-provided linear FB, optional `/dev/fb0`-like node) | Boot-time FB already in T007's scope. Lets a compositor show pixels before any real GPU driver exists. [I] | early desktop | T007 claimed | T007 |
| **PRIME / dma-buf** (DRM_IOCTL_PRIME_HANDLE_TO_FD 0x2d, FD_TO_HANDLE, DMA_BUF_IOCTL_SYNC, DMA_BUF_SET_NAME) [S H1 drm.h, dma-buf.h] | Buffer sharing as an fd. Needed for zero-copy GPU clients (linux-dmabuf protocol [S H3]), screen capture via PipeWire, and sharing between devices. | GPU rendering, mesa/gbm, PipeWire video | Absent. Not needed for software rendering. | T023, T005 |
| **udmabuf** (`linux/udmabuf.h` exists [S H1]) | Make a dma-buf from a memfd. Useful for virtio-gpu and for testing without a GPU. [I] | testing, virtio-gpu | Absent | later |
| **Sync objects and sync_file** (DRM_IOCTL_SYNCOBJ_*, DMA_BUF_IOCTL_EXPORT/IMPORT_SYNC_FILE) [S H1; T Xwayland imports drmSyncobj*] | Explicit GPU sync. Xwayland needs it with some drivers. | GPU path, Xwayland | Absent | later, GPU stage |
| **virtio-gpu driver** (drm virtgpu_drm.h exists [S H1]) | The practical first real KMS driver in QEMU. 2D scanout only needs dumb buffers. [I] | QEMU testing | Absent | T022 (PCI), T023 |

### Stage 4: audio (PipeWire)
| Interface | What | Notes |
|---|---|---|
| **ALSA-style PCM/control device nodes** (`/dev/snd/*`, ioctl heavy, mmap of the ring) | PipeWire's alsa plugin is ioctl/mmap/poll on these via libasound. [T spa-alsa import list] | Needs a driver (Intel HDA or virtio-snd [I]) plus T022/T023. Largest ioctl surface of all stages. |
| **mlock, prctl, SCHED_FIFO** | Real-time threads for audio. [T: libpipewire imports mlock/prctl and does not import sched_setscheduler (my filter, confirmed by W15 via L15). The pipewire rt module imports setpriority and sched_get_priority_max/min, per W03's note via L15, not re-checked by me] | A1 has sched_yield but none of sched_setscheduler, setpriority, sched_get_priority_*, mlock or prctl. |
| **memfd, mmap, eventfd, timerfd** | Same as stage 1. | |

## Suggested staged order [I]
1. **Process and fd basics** (T008, T009, T010, T025): fd table, mmap shared, poll hook on files.
2. **IPC set**: AF_UNIX stream (socketpair is only needed by libseat and the libwayland test suite, so it can come after the rest), sendmsg/recvmsg with SCM_RIGHTS, SO_PEERCRED, then epoll, eventfd, timerfd, ppoll, memfd_create. These unblock libwayland and PipeWire and are testable in QEMU with plain userspace programs (no hardware).
3. **`/dev` and input**: device nodes, evdev for the T007 keyboard, a hotplug event design.
4. **Display minimum**: Limine framebuffer as the first scanout, then a DRM/KMS device with dumb buffers (virtio-gpu in QEMU). Enough for a pixman-rendered compositor. No dma-buf needed yet.
5. **Seat and VT**: seatd-style fd handout, VT/KD ioctls (T021).
6. **dma-buf, PRIME, syncobj** for GPU clients and Xwayland, then audio (virtio-snd or HDA).
Reason: stages 1 to 2 need no hardware, so they can be validated in QEMU early.

## Cross-check
- **A1 (SYSCALL-ABI.md)**: of the interfaces above, only poll, select, pipe2, dup3, fcntl, ioctl, ftruncate, mmap, mremap, madvise, flock, getrandom, clock_gettime, openat and getdents64 are in the subset (checked with `rg` over `syscall.h`). Missing from the subset and needed: socket family, sendmsg/recvmsg, accept4, epoll_*, eventfd2, timerfd_*, signalfd4, memfd_create, inotify_*, ppoll, statx, fallocate. Numbers 0..511 are Linux-compatible, so these can be added with Linux numbers when implemented [S A1].
- **A2 (ARCHITECTURE.md)**: "Wayland first, loosely coupled to the kernel", "hardware ... exposed as files" and "Linux syscalls beside native ones" all agree with using the Linux DRM/evdev/epoll interfaces. "Loosely coupled" is compatible with a DRM-like node. PHILOSOPHY ("everything is a file", no forced AI) raises no conflict.
- **Possible mismatch [I]**: ARCHITECTURE says native `/dev`-style layout is a design choice (combined Unix and Windows layout); a `/dev` and `/run` (or XDG_RUNTIME_DIR) must exist for Wayland clients, so those paths should stay Unix-like.

## Cross-check with sibling notes (d2fa8f94 W01, 6e721bae W04), done 2026-11-28
- **Agree:** libwayland needs epoll, signalfd, timerfd, eventfd, sendmsg/recvmsg with SCM_RIGHTS, mmap of shared fds (W01 from source, me from binary imports). Input needs evdev plus a udev-like device database (libinput, libudev). Seat access via libseat. DRM/KMS with dumb buffers; dma-buf and syncobj only for the GPU path. Both siblings list the same open question as my gap 3 (Linux DRM ABI vs native).
- **Added from W04:** D-Bus transport row above; inotify was already present.
- **Added from W01:** a headless compositor with a pixman renderer and `wl_shm` needs no DRM device at all, so my stages 1 to 3 are enough for a first software-only compositor milestone. But wlroots links libdrm unconditionally (W01 [S]), so libdrm must build and link even when no `/dev/dri` exists; that is userspace only. udev options named by W01: eudev, libudev-zero or an own implementation [I, theirs].
- **socketpair resolved:** W01's source count and my binary imports were both right. See the stage 1 table row.
- **Version note:** my H4 data is the installed binaries (wayland 1.26.0, libinput 1.32.0, Xwayland 24.1.14); W01's source data is upstream main (libwayland 1.26.90). Not a contradiction, different snapshots.
- **Corrected in this note:** I had said libseat was not found on host; it is present (seatd 0.9.3-1). Fixed above.
- **Review credit:** W15 (via L15) verified syscall presence/absence, TODO references, package versions and nm imports, and resolved the socketpair question.
- **No contradiction found** with W01 or W04 on the interface list. I did not re-verify their claims.

## Gaps and open questions for L15 to relay
1. No TODO task covers AF_UNIX sockets, SCM_RIGHTS, epoll/eventfd/timerfd, memfd, or inotify. They block libwayland entirely.
2. No task covers a DRM/KMS framework, evdev, or a device-event mechanism. Decision needed: Linux-compatible `libudev` shim versus a native event interface.
3. Whether to target Linux-ABI ioctl numbers for DRM (lets stock mesa and libdrm work) or a native graphics API. Atlas/JJ decision; the rest of this note assumes Linux-compatible.
4. Unverified: all Linux kernel *semantics* (e.g. exact DRM master rules, memfd sealing behavior, epoll edge-trigger rules). Next step if wanted: read the kernel docs URLs above and upgrade [I] items to [S].
