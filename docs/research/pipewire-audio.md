<!-- SPDX-License-Identifier: MIT -->
# PipeWire and the Axiovarn audio stack (research notes for T018)

Author: L15-W03. Date: 2026-11-28. Status: research notes, not a decision.
Label legend: **[S]** sourced (a document says so), **[T]** tested (I ran a command on Mother's installed packages), **[I]** inferred (my reasoning, not verified). No Axiovarn kernel or QEMU test was run for this note. Mother's PipeWire is Linux-built, so [T] only describes what that build uses, not what Axiovarn must provide.

## Sources
| Ref | What | Read | Version |
|---|---|---|---|
| A | PipeWire design docs, https://docs.pipewire.org/page_design.html | 2026-11-28, search snippet in my read; reviewer W15 read the page and reports 1.6.12 (not independently re-verified by me) | 1.6.12 as read on 2026-11-28 |
| B | WirePlumber design docs, https://pipewire.pages.freedesktop.org/wireplumber/design/understanding_session_management.html | 2026-11-28, search snippet in my read; reviewer W15 reports WirePlumber 0.5.19 on the docs (not re-verified by me) | 0.5.19 as read on 2026-11-28 |
| C | FreeBSD port pipewire-spa-oss, https://www.freshports.org/audio/pipewire-spa-oss/ and -ng variant | 2026-11-28, search snippet only. The port `pipewire-spa-oss` exists ("PipeWire SPA plugin implementing a FreeBSD OSS backend"). The `-ng` fork and its license were NOT confirmed. | n/a |
| D | Local `pacman -Qi`, `ldd`, `nm -D`, `ls` on Mother | 2026-11-28 | pipewire 1.6.9, wireplumber 0.5.18, sndio 1.10.0, alsa-lib 1.2.16.1, bluez 5.87 |
| E | docs/PHILOSOPHY.md, LICENSING.md, ARCHITECTURE.md in this repo | 2026-11-28 | main at merge |

Caveat: I read A, B and C only as search snippets. Reviewer W15 opened the PipeWire and WirePlumber design pages (A, B) and found them consistent with this note, except for the versions fixed above; I did not re-check that myself. C is still snippet-only.

## 1. Architecture
- PipeWire moves audio and video between nodes in a graph. It does not react to hardware events by itself. A session manager does that, and the usual one is WirePlumber. [S: A, B]
- WirePlumber is a daemon with plugins. It enables devices when they appear (for example on ALSA), creates and configures nodes, links nodes, and applies policy. Device monitors are SPA plugins loaded by WirePlumber. [S: B]
- SPA ("Simple Plugin API") plugins are dynamically loadable objects and implement the graph nodes. [S: A]
- Both projects use the same "SPA JSON" config format, so config is plain text files, which fits "everything is a file" in PHILOSOPHY.md. [S: B, E]
- Installed SPA plugin directories on Mother: alsa, audioconvert, audiomixer, audiotestsrc, avb, bluez5, control, filter-graph, v4l2, videoconvert, videotestsrc, support, aec. Only `alsa` is an audio hardware backend; there is no OSS or sndio directory. [T: D]
- The `pipewire` binary links only libpipewire, libc and libgcc_s. The daemon itself is light on dependencies. [T: D]
- Clients (including the PulseAudio compatibility server `protocol-pulse`) talk to the daemon over the native protocol module. [T: D, module files present]

## 2. What PipeWire needs from the OS
Observed from imported symbols and files of the 1.6.9 build [T: D], with reasoning on what that means for Axiovarn [I]:

| Need | Evidence [T] | What Axiovarn needs [I] |
|---|---|---|
| Unix domain sockets, passing file descriptors | protocol-native imports `socket`, `socketpair`, `sendmsg`, `recvmsg` | AF_UNIX stream sockets with SCM_RIGHTS-style fd passing. I could not confirm SCM_RIGHTS by symbol, since it is a constant. The use of sendmsg/recvmsg strongly suggests it. |
| Shared anonymous memory | libpipewire imports `memfd_create`, `mmap64` | Sealed-or-plain anonymous memory objects that can be passed as fds and mmap'd by several processes. |
| Event loop primitives | libspa-support imports `eventfd`, `timerfd_create`, `epoll_create1` | epoll-like readiness API, eventfd, timer fds. Could be replaced by kqueue-style or native equivalents, but upstream code expects these. |
| Memory locking | libpipewire references `mlockall` | mlock/mlockall so audio buffers do not page out. |
| Realtime priority | `libpipewire-module-rt.so` and `-rtkit.so` talk to D-Bus (rtkit). `libpipewire-module-rt.so` imports (nm -D, re-checked 2026-11-28): `setpriority`, `sched_get_priority_max`, `sched_get_priority_min`, `pthread_setschedparam`, `pthread_getschedparam`, `getrlimit64`, `setrlimit64`, `gettid`, `syscall`, plus 18 libdbus symbols (rtkit path). No direct `sched_setscheduler` import. | A realtime or high-priority scheduler class and a way to grant it to an audio thread without root. The D-Bus path is Linux-specific. A native grant mechanism would need a patch or a replacement module. Note that T008 (scheduler) is owned by L05. |
| Device access | `spa/alsa` plugin links alsa-lib (`snd_pcm_open`) | A PCM device API. See section 3. |
| D-Bus | rt, rtkit, portal, bluez5 modules use libdbus | Optional for a first stack. Needed for rtkit, sandbox portals and Bluetooth. |

## 3. Device layer options
PipeWire's only mainstream audio backend in the 1.6.9 build is ALSA. Options for the layer under it:
1. **ALSA-like kernel API** (character devices plus ioctls and mmap'd ring buffers). Best upstream fit. But alsa-lib is LGPL-2.1-or-later [T: D], and the Linux ALSA ioctl ABI would have to be re-implemented from specs. A big job, and it risks copying design we do not need. [I]
2. **OSS-style API** (`/dev/dsp` with open, read, write, ioctl). Small, simple and "everything is a file". FreeBSD has a PipeWire OSS backend as a separate port, `pipewire-spa-oss`, so an OSS backend for PipeWire has precedent, though it is third party. A `-ng` fork port also exists, but the fork and its license were not confirmed. [S: C, snippet-only] Not in upstream PipeWire on Mother. [T: D]
3. **sndio** (OpenBSD, ISC license [T: D]). A small server plus library with a simple API. I found no PipeWire sndio backend in search. [S: C, negative result from one search, not proof] A sndio SPA plugin would have to be written. [I]
4. **Small custom mixer** (an Axiovarn daemon: mix PCM from clients to one device, with per-app volume). Lowest dependency. Lacks routing, Bluetooth, screen-capture audio and the PulseAudio/JACK compatibility that desktop apps expect. [I]

## 4. Licenses
All from `pacman -Qi` on Mother [T: D]; the compatibility conclusions are mine [I].
- PipeWire 1.6.9: MIT and LGPL-2.1-or-later (the COPYING file I opened is MIT, Wim Taymans). WirePlumber 0.5.18: MIT. sndio 1.10.0: ISC. alsa-lib: LGPL-2.1-or-later. bluez 5.87: GPL-2.0-only.
- docs/LICENSING.md says third-party components keep their upstream licenses, are listed in docs/THIRD-PARTY.md, and statically linked LGPL needs a relinking provision. [S: E] Shipping PipeWire as separate dynamically loaded userspace programs fits that. [I]
- bluez is GPL-2.0-only. Running it as a separate daemon is fine in principle. Linking it into non-GPL code is not. Needs review by whoever owns licensing before any import. [I]
- PipeWire is not GPL and is user-space, so it does not touch the draft syscall exception. [I]

## 5. Staged recommendation
docs/ARCHITECTURE.md already says "PipeWire first, original subsystem possible later". [S: E] These stages are consistent with that. All are [I].
1. **Stage 0, prerequisites (no audio yet):** the kernel provides AF_UNIX sockets with fd passing, anonymous shared memory, epoll-like polling, eventfd and timerfd, mlock, and a way to give a thread a realtime class. These are generally useful, not audio-specific. Ask the owners of T007 and T008 whether these are on their plans.
2. **Stage 1, first sound:** a small OSS-style `/dev/dsp` device for QEMU's emulated cards (Intel HDA or AC97; to be chosen by whoever writes the driver). Plus a tiny test tool that plays a generated tone. In QEMU, verify with the `wav` audio backend and a recorded file, with `-display none`. Not done by me.
3. **Stage 2, mixer:** a minimal userspace mixer daemon (or sndio port, ISC licensed) so more than one program can play. Gives per-app volume and a place for a stable client API.
4. **Stage 3, PipeWire + WirePlumber:** port PipeWire with an OSS SPA plugin (written or adapted from the FreeBSD one after a license check) and the PulseAudio compatibility module. Disable the D-Bus-only modules at first. Keep config as plain files.
5. **Stage 4, later:** native rt grant, Bluetooth and camera, and the "original subsystem" decision, if still wanted.
Reasoning for OSS over ALSA-like first: smaller ABI to design and test, and a precedent exists. Cost: fewer upstream plugins work unchanged. Risk to flag: the OSS plugin is third party; its quality and license must be checked before any reuse. [I]

PHILOSOPHY.md check: no mandatory daemon or account, config stays in text files, no telemetry; audio must not depend on AI. [S: E]

## 6. Bluetooth and camera (short)
PipeWire has a `bluez5` SPA plugin for Bluetooth audio, and `v4l2` for cameras [T: D, directories present]; both are Linux-specific in practice (BlueZ over D-Bus and HCI sockets, V4L2 ioctls) [I]. Bluetooth would need a Bluetooth stack and BlueZ (GPL-2.0-only) or a replacement; cameras need a USB video class driver and a V4L2-like or custom API. Both come well after Stage 3. libcamera is not installed on Mother, so I did not examine it. [T: D]

## Not verified
- Source C (FreeBSD port pages) was read as snippets only. A and B were snippets in my read; W15 reports reading them.
- bluez GPL-2.0-only flag is consistent with docs/LICENSING.md (third-party components keep upstream licenses; GPL-2.0-only code is not to be linked into other-licensed code).
- No QEMU, kernel or audio test was run.
- fd-passing via SCM_RIGHTS, and whether the rt module needs more than rtkit, were inferred, not traced with strace.
