<!-- SPDX-License-Identifier: MIT -->
# Wayland compositor options for Axiovarn (T018, part 1)

Author: L15-W01. Read date for every source: 2026-11-28. Research notes only, no kernel code.

Claim labels: **[S]** sourced (read in the cited file), **[T]** tested (I ran it), **[I]** inferred (my reasoning, not checked against a running Axiovarn). Nothing here was built or run on Axiovarn; the only **[T]** items are source-tree measurements.

## 1. Wayland essentials

- A compositor is a server on an `AF_UNIX` stream socket. Clients send requests and receive events; objects are named by 32-bit IDs; the wire format is 32-bit words. Buffers move out of band: file descriptors travel as `SCM_RIGHTS` ancillary data. **[I]**, consistent with libwayland's use of `sendmsg`/`recvmsg`/`SCM_RIGHTS` below **[T]**.
- Core globals: `wl_compositor`, `wl_shm` (shared memory pixel buffers), `wl_seat` (keyboard, pointer, touch), `wl_output`, `wl_data_device_manager`. Window management is not core; desktop windows use `xdg-shell` from wayland-protocols. **[I]**
- GPU buffers use `linux-dmabuf`. A compositor with no GPU can run on `wl_shm` plus a software renderer only. **[I]**
- Reference implementation: libwayland (`wayland-server`, `wayland-client`). The event loop in `src/event-loop.c` includes `sys/epoll.h`, `sys/signalfd.h` and `sys/timerfd.h`; `wayland-server.c` includes `sys/eventfd.h`. **[T]** (`rg` over `wayland` @ f2ecaa6).

## 2. Kernel interfaces needed (what the Axiovarn kernel must offer)

| Layer | Needs | Basis |
|---|---|---|
| libwayland | `epoll_create1`, `epoll_wait`, `signalfd`, `timerfd_create`, `eventfd`, `accept4`, `sendmsg`/`recvmsg` with `SCM_RIGHTS`, `mmap` of shared fds | **[T]** symbol counts in `wayland/src`. `socketpair` appears only in `src/wayland-os.c` (`wl_os_socketpair_cloexec`), called only from `tests/`, so it is needed by the test suite, not the shipped libraries. Verified independently by W15 |
| Input | evdev-style device nodes plus a udev-like device database, via libinput | **[S]** wlroots and Weston both depend on `libinput` (meson files) |
| Seat/session | libseat (seatd, logind or built-in backend) for device access without root | **[S]** `wlroots/backend/session/meson.build`, `weston/libweston/meson.build` |
| Display | DRM/KMS: libdrm, atomic modesetting, dumb buffers; `libudev` for device discovery | **[S]** both meson files; `libdisplay-info`, `libliftoff`, `hwdata` optional in wlroots' DRM backend |
| GPU path (later) | GBM, EGL, GLESv2 or Vulkan, dma-buf, DRM syncobj | **[S]** wlroots `render/` has `gles2`, `vulkan`, `dmabuf_linux.c`, `drm_syncobj.c` |
| No GPU path | `wl_shm` plus pixman renderer, and a headless backend | **[S]** wlroots has `render/pixman` and `backend/headless`; libweston has `renderer-pixman` and `backend-headless` |

Consequence **[I]**: our syscall ABI is Linux x86-64 compatible (`docs/SYSCALL-ABI.md`), so epoll, signalfd, timerfd and eventfd are the likely first gaps. The harder dependency is a DRM/KMS-compatible device interface, which is a large kernel and driver project. The first milestone should therefore avoid DRM entirely (headless backend, software renderer) and only later add a KMS shim over a virtio-gpu or framebuffer driver.

## 3. Candidates

Sizes are lines of C and headers excluding `tests/` and `protocol/` directories, from a depth-1 clone in `~/.cache/axiovarn/L15-W01/src` **[T]**. They are a rough scale, not a quality measure.

| Candidate | Version read | License | Size | Hard dependencies | Notes |
|---|---|---|---|---|---|
| libwayland | main @ f2ecaa6, 1.26.90 | MIT **[S]** `wayland/COPYING`, `meson.build` | 15.2k LOC in `src/` (18.6k with `cursor/` and `egl/`; `tests/` and `protocol/` excluded) **[T]** | libffi, expat (inferred, common) **[I]** | Prerequisite for every option below. |
| wlroots | master @ b79e7f2, 0.21.0-dev; 0.20.0 tagged 2026-03-26, latest tag 0.20.2 (2026-07-07) **[T]** `git tag` dates | MIT **[S]** `LICENSE` | 106k LOC **[T]** | wayland-server, libdrm, xkbcommon, pixman always; libseat + libudev for DRM/libinput; libinput; EGL/GLES2/gbm for the GL renderer **[S]** `meson.build` | A library for building compositors, not a desktop. Backends: drm, libinput, x11, wayland, headless. Ships `tinywl`, a minimal compositor. Sway and labwc are built on it. |
| Weston / libweston | main @ c8d00e2, 16.0.90; 16.0.0 tagged 2026-07-14, latest tag 16.0.2 (2026-10-26) **[T]** `git tag` dates | MIT/Expat **[S]** `meson.build`, `COPYING` | 200k LOC **[T]** (includes shell, clients, all backends) | wayland >= 1.21, pixman, xkbcommon, libinput, libevdev, libdrm >= 2.4.108, threads; optional lcms2, EGL, Vulkan; libseat for the launcher **[S]** | Reference compositor with a basic shell and test clients. Backends: drm, headless, x11, wayland, rdp, vnc, pipewire. Pixman and no-op renderers exist. |
| Smithay | master, 0.7.0 | MIT **[S]** `Cargo.toml` | not measured | Rust >= 1.88; crates drm, gbm, libinput (`input`), libseat, udev, wayland-server, xkbcommon, pixman, optional ash (Vulkan), x11rb, winit **[S]** | Rust library. Needs a Rust toolchain on Axiovarn and a port of `std` for our target; far from musl-C-first plan in `docs/ARCHITECTURE.md`. **[I]** |
| Mutter | main, meson version 51.1 (not re-read by W15); Gentoo ebuild 49.7 (not re-read by W15) | GPL-2.0-or-later **[S]** `README.md` ("version 2 or later"); `COPYING` is the GPLv2 text | not measured | glib >= 2.81.1, libinput >= 1.31, libdrm, gbm, EGL, wayland-server/protocols, xkbcommon, libei, udev, gudev; logind through libsystemd or libelogind **[S]** `meson.build` | GNOME shell stack. Heavy dependency tree. |
| KWin | master, 6.8.80 | GPL-2.0-or-later **[S]** `src/main.cpp` (`SPDX-License-Identifier: GPL-2.0-or-later`) and `README.md` ("KWin's license (GPLv2+)") | not measured | Qt >= 6.11, KWayland, epoxy/EGL, libinput >= 1.31, libdrm, gbm, xkb, libdisplay-info, Plasma wayland protocols **[S]** `CMakeLists.txt` | Ties us to Qt and KDE Frameworks. Relevant to the "Plasma style customization" goal in `docs/ARCHITECTURE.md`, but a late target. **[I]** |

Not surveyed (time): Hyprland, river, labwc, Cage. wlroots-based ones inherit wlroots' port cost. Cage, labwc and Sway are wlroots clients. **[I]**

## 4. Recommendation: first port target

**wlroots, starting with `tinywl` on the headless backend and pixman renderer, after libwayland.**

Why **[I]**, weighed against the sourced facts above:

1. License fit: MIT, no copyleft interaction with `docs/LICENSING.md`. Same for Weston and Smithay; Mutter and KWin are GPL-2.0-or-later, workable but they pull large GPL stacks.
2. Smallest C code base that is a real compositor library (106k LOC against Weston's 200k including its shell). Everything optional is a meson feature flag, so a first build can drop DRM, libinput and GL entirely.
3. Fits `docs/PHILOSOPHY.md`: a library lets Axiovarn write its own, fully customizable desktop on top (our original shell), instead of inheriting someone else's shell. No telemetry or AI hooks in the dependencies read.
4. A software-only milestone is possible: headless backend + pixman + `wl_shm` needs libwayland, pixman, xkbcommon, libdrm headers (it is linked unconditionally) and the epoll-family syscalls. No GPU driver is required.

Weston stays the **conformance companion**, not the first port: its `weston-simple-shm` style clients and headless backend give us test clients **[I]**. Its size and bundled shell are less useful to us. Smithay waits until Rust is a goal. Mutter and KWin only become interesting after a real GPU stack and glib/Qt exist.

## 5. Suggested stages (for L15 to schedule)

1. musl-built libwayland with a trivial server and client exchanging a `wl_shm` buffer over `AF_UNIX`; expose the missing syscalls from section 2 to the kernel teams. **[I]**
2. wlroots headless + pixman + tinywl; render one client to an in-memory buffer; compare a hash in a QEMU serial log. **[I]**
3. Add libinput/evdev, then a KMS shim over virtio-gpu or the Limine framebuffer. **[I]**
4. GL renderer after a GPU driver plan exists.

## 6. Open points and blockers

- `libudev` and `libseat` need Axiovarn answers (eudev, libudev-zero or our own). Not decided. **[I]**
- Smithay, Mutter and KWin LOC not measured; their dependency lists come from build files only.
- Nothing was built or run on Axiovarn.

Verification: L15's worker W15 re-cloned and checked commits, tags, dates, versions, licences and wlroots/Weston line counts at d2fa8f94 (reported via L15). W15 did not re-read the Mutter meson version or the Gentoo 49.7 ebuild.

## Sources (all read 2026-11-28)

- https://gitlab.freedesktop.org/wlroots/wlroots (`meson.build`, `LICENSE`, `backend/*/meson.build`, `render/meson.build`, master @ b79e7f2)
- https://gitlab.freedesktop.org/wayland/weston (`meson.build`, `COPYING`, `libweston/meson.build`, main @ c8d00e2)
- https://gitlab.freedesktop.org/wayland/wayland (`meson.build`, `COPYING`, `src/`, main @ f2ecaa6)
- https://raw.githubusercontent.com/Smithay/smithay/master/Cargo.toml (0.7.0)
- https://gitlab.gnome.org/GNOME/mutter/-/raw/main/meson.build
- https://invent.kde.org/plasma/kwin/-/raw/master/CMakeLists.txt, `README.md`, `src/main.cpp`
- Release dates: `git tag` dates in the wlroots and Weston clones above (annotated tags, same dates as the tagged commits).
- https://gitlab.gnome.org/GNOME/mutter/-/raw/main/README.md and `COPYING`
- https://mirrors.kernel.org/gentoo-portage/x11-wm/mutter/mutter-49.7.ebuild (packager's list)
