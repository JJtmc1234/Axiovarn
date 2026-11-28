<!-- SPDX-License-Identifier: MIT -->
# Desktop shell and toolkit options for Axiovarn

Task T018, part by L15-W04. Date: 2026-11-28. Research notes only, no kernel code.

**Evidence labels.** *[tested]* = observed on Mother today. *[sourced]* = taken from a cited URL read today.
*[inferred]* = my reasoning, not checked. *[recall]* = from my own background knowledge, **not verified this session**; treat as a lead to check.
Web search in this session returned snippets only; I did not open the upstream LICENSE files, so most license claims are *[recall]* and must be confirmed before anyone relies on them.

## 1. Assumptions from project docs
- Wayland first, PipeWire first, "original native desktop with Plasma style customization" (docs/ARCHITECTURE.md). Linux syscalls run beside native ones; musl first, glibc for compatibility.
- Everything customizable, no forced AI, no mandatory accounts or telemetry (docs/PHILOSOPHY.md).
- Targets: 4 cores, 8 GB RAM, integrated graphics, UEFI; x86-64 first, then AArch64 (docs/TARGET.md).

## 2. What any Wayland desktop needs from the OS *[inferred]*
Rather than ranking projects by looks, the portability question is which kernel/userspace interfaces they pull in:
- DRM/KMS and GBM/dmabuf for display, and a Mesa driver (software llvmpipe in QEMU first, virtio-gpu next). This is the largest kernel-side item: a Linux-compatible DRM ioctl surface, or a native graphics driver model plus a shim.
- evdev/libinput for input, udev-like device enumeration, and a seat manager (seatd or logind). Many DEs assume systemd-logind; Axiovarn's init is original, so logind-free operation matters.
- Syscalls and fds: epoll, eventfd, timerfd, signalfd, memfd_create, AF_UNIX with SCM_RIGHTS fd passing (Wayland cannot work without it), mmap of shared memory, inotify for config watching.
- D-Bus (session and system) for portals, notifications, settings, and PipeWire session management.
A Linux-ABI kernel that passes those is the real gate; the choice of toolkit comes second.

## 3. Toolkits
Installed sizes and licenses below come from `pacman -Qi` on Mother (Arch package metadata) *[tested]*.

| Toolkit | Local version | License (pkg metadata) | Installed | Direct deps | Notes |
|---|---|---|---|---|---|
| GTK4 | 4.24.1 | LGPL-2.1-or-later *[tested]* | 54 MiB | 49 listed, incl. glib, cairo, pango, gstreamer, cups, colord, X11 libs *[tested]* | Mature Wayland backend *[recall]*. Heavy chain (GStreamer, CUPS, X11 libs are hard deps in Arch's build) *[tested]*. Theming via CSS is flexible *[recall]*. |
| Qt6 base | 6.12.0 | GPL-3.0 / LGPL-3.0 / commercial *[tested]* | 67 MiB (+5 MiB qt6-wayland) | ~45 incl. ICU, OpenSSL, krb5, systemd-libs, D-Bus *[tested]* | Best fit for "Plasma style customization" because QML/Qt Quick is how KDE builds its shell *[recall]*. LGPL-3 means dynamic linking only for proprietary apps *[inferred]*. Qt Company controls commercial terms *[recall]*. |
| Flutter | not installed | BSD-style for Flutter's own code *[sourced: flutter.googlesource.com linux.dart header, via search snippet]* | n/a | Official Linux embedder uses GTK *[sourced but stale: discourse.ubuntu.com/t/flutter-wayland-support-under-development/17195, a 2020-era thread describing X11-only support; not used in the recommendation]*; Sony's embedder avoids GTK/X11 and uses Wayland or DRM, BSD-3-Clause *[sourced: github.com/sony/flutter-embedded-linux, snippet]* | Good for app UIs and kiosk shells; not a system toolkit for existing Linux apps. Dart/engine toolchain is a large port target *[inferred]*. |
| EFL | not installed | Per-component: BSD-2-Clause for most core libs (evas, ecore, edje, efreet...), LGPL for eina, eio, eldbus, elementary and the umbrella `efl` lib, per COPYING: evil, eet, eo, evas, ecore, efreet, eeze, ephysics, edje, emotion, eolian, elua = BSD; eina, emile, eio, eldbus, ethumb, elementary, efl = LGPL; ector = FTL or GPL (dual); embryo = COPYING.SMALL (a 2-clause BSD-style notice, plus a zlib-style notice for code from the original Small/Pawn language, per licenses/COPYING.SMALL fetched 2026-11-28; the EFL README calls it "same as ZLib license"); dns = COPYING.DNS; C# and C++ bindings = ASL; edje/epp and generic/evas = GPL (separate binaries). COPYING says linked together the result is effectively LGPL, or GPL if escape is used *[sourced: COPYING and README.md, Enlightenment/efl master on raw.githubusercontent.com, read 2026-11-28, no release tag checked]* | n/a | Small footprint was a design goal *[recall]* | Tiny community now *[recall]*; risky as a foundation. |
| iced / libcosmic (Rust) | not installed | COSMIC desktop: GPL-3.0-or-later *[sourced: en.wikipedia.org/wiki/COSMIC_desktop, snippet]*. libcosmic: **MPL-2.0** *[sourced: LICENSE of pop-os/libcosmic master, raw.githubusercontent.com, read 2026-11-28]* (file-level copyleft; permissive enough to link from other licenses *[inferred]*) | n/a | Rust crates; compositor builds on Smithay *[sourced: wiki.archlinux.org/title/Libcosmic, snippet]* | Rust fits the project's language list *[inferred]*. Young ecosystem. |
| Custom/native | n/a | whatever we choose | n/a | n/a | Matches the long-term goal, but is years of work for text shaping, accessibility, input methods, and theming. Do not start here *[inferred]*. |

## 4. Existing desktops
Versions below are only those I could source; the rest are *[recall]* and unverified.
- **GNOME.** GTK/libadwaita, Mutter compositor, strong Wayland support, but opinionated design and systemd/logind coupling *[recall]*. Customization is via extensions that break across releases *[recall]*. That is the weakest fit for "everything is customizable".
- **KDE Plasma.** Qt/QML, KWin, most configurable mainstream DE *[recall]*. Closest to the stated "Plasma style customization". Largest dependency set (KDE Frameworks) *[recall]*. Plasma Wayland session works on non-systemd distros with caveats *[recall]*.
- **Xfce.** GTK, historically X11 first; Wayland support was still in progress at my last knowledge *[recall]*. Light, but not Wayland-native today as far as I know.
- **COSMIC.** Rust, stable 1.0 shipped with Pop!_OS 24.04 on 2025-12-11, the 2025-12-11 date is *[sourced: omgubuntu.co.uk/2025/12/pop_os-24-04-lts-stable-release, search snippet]*. The Wikipedia infobox "Stable release" field, fetched 2026-11-28, reads 1.11.0, 20 October 2026 *[sourced: en.wikipedia.org/wiki/COSMIC_desktop, fetched page]*. My earlier "1.2.0 (2026-07-01)" came from a search summary and was wrong; it is withdrawn. GPL-3.0-or-later (Wikipedia infobox License field, fetched page). Modular, Rust fits Axiovarn, but depends on its own compositor and D-Bus/logind services *[inferred]*.
- **Compositor libraries and light shells.** wlroots tag 0.20.0 dated 2026-03-26, latest tag 0.20.2 dated 2026-07-07 *[sourced: git tag dates from a clone of wlroots, reported by L15-W01 via L15; I did not re-run it]*. A Phoronix snippet suggested "Feb 2026"; that is unverified and superseded by the git tags; MIT license (LICENSE file is the MIT permission text, copyright Drew DeVault and wlroots contributors) *[sourced: LICENSE and meson.build (`license: 'MIT'`) from a git clone of gitlab.freedesktop.org/wlroots/wlroots, reported by L15-W15 via L15; also raw.githubusercontent.com/swaywm/wlroots/master/LICENSE, GitHub mirror, fetched by me 2026-11-28]*; used by Sway, Wayfire, labwc *[sourced, same snippet]*. wayland 1.26.0 MIT, libxkbcommon 1.13.2 MIT, libinput 1.32.0 MIT, Mesa 26.2.5 MIT AND BSD-3-Clause AND SGI-B-2.0 *[tested, pacman -Qi]*; Qt6 also carries Qt-GPL-exception-1.0 *[tested, pacman -Qi]*. A wlroots compositor plus a small panel is the smallest realistic first desktop *[inferred]*.

## 5. XWayland and legacy apps
Xwayland 24.1.14 is 2.35 MiB installed with permissive licenses (MIT, BSD, X11 family) *[tested]*. It needs Mesa, libdrm, libepoxy, libei and a Wayland compositor that implements the xwayland-shell protocol *[tested deps; protocol detail recall]*. Wine (Axiovarn's Windows plan) and many games still use X11 paths, so XWayland is needed for the Gaming and Developer editions *[inferred]*. Rootless XWayland can start later than the first compositor.

## 6. Fit with docs/PHILOSOPHY.md *[inferred]*
- Customizable: KDE/Qt and wlroots-based shells with plain config files score best; GNOME worst.
- No forced AI: none of the above forces it in the form I know *[recall]*. Any Axiovarn AI features should be optional packages with no dependency from the shell.
- Plain-file config: prefer toolkits whose settings live in INI/TOML/CSS files, and avoid hard dependency on dconf/GSettings binary stores (GTK4 lists dconf as a dependency *[tested]*).
- Licensing: docs/LICENSING.md (JJ, Q94 option B, 2026-11-28) says original system libraries are LGPL-3.0-only, original tools MIT, and third-party components keep their upstream licenses, so a Qt/GTK/wlroots/GPL desktop stack may be imported under its own terms; LGPL static linking needs a relinking provision. The question is now mainly about *original* shell code. Earlier note: avoid GPL-only linking decisions in core shell libraries if the project wants an MIT or permissive base; LGPL toolkits (GTK, Qt) allow proprietary apps if dynamically linked *[inferred]*. Needs JJ's call.

## 7. Staged recommendation *[inferred]*
1. **Stage 1: terminal and compositor.** Port Wayland (MIT) and libxkbcommon, libinput, Mesa llvmpipe, then run a wlroots-based compositor (e.g. labwc or Sway class) with a Wayland-native terminal (foot or similar). Verify headless in QEMU first with serial logs, then virtio-gpu. Kernel prerequisites are in section 2.
2. **Stage 2: panel, launcher, PipeWire, XWayland.** Add a small panel/launcher (e.g. layer-shell based), PipeWire plus WirePlumber, seatd, and rootless XWayland. Choose one default toolkit, GTK4 or Qt6, based on JJ's decision below.
3. **Stage 3: full desktop.** Either adopt and trim KDE Plasma (best match for the stated customization goal, heavy porting) or build an original shell on Qt/QML, reusing the compositor from stage 1. A fully original toolkit is out of scope for 1.0.

## 8. Open questions for JJ
1. Is the "original native desktop" an original *shell* on an existing toolkit, or an original toolkit as well?
2. Preferred default toolkit: Qt (customization, Plasma lineage) or GTK (lighter licensing, GNOME apps)?
3. Under docs/LICENSING.md, original shell libraries would be LGPL-3.0-only and tools MIT. Should an original shell be a library or a tool, and is importing GPL components such as COSMIC (GPL-3.0-or-later) acceptable?
4. Should the desktop work without D-Bus and logind, or may we port them?
5. How much GPU driver surface is acceptable in the kernel (Linux DRM compatibility vs. native)?
6. Is Rust required for new shell components?

## 9. Not verified
(wlroots, EFL and libcosmic licenses were verified in the 2026-11-28 update above, from master branches, not release tags.) GNOME/KDE/Xfce current versions and Wayland status; actual dependency weight of any non-installed option; portability of anything to Axiovarn (no kernel exists to test against).

Sources (read 2026-11-28; Wikipedia, EFL, libcosmic and wlroots files fetched, others search snippets only): en.wikipedia.org/wiki/COSMIC_desktop; wiki.archlinux.org/title/Libcosmic; omgubuntu.co.uk/2025/12/pop_os-24-04-lts-stable-release; phoronix.com/news/wlroots-0.20-released; github.com/sony/flutter-embedded-linux; discourse.ubuntu.com/t/flutter-wayland-support-under-development/17195.
