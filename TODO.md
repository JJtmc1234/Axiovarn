# TODO (Archie is the only writer)

States: AVAILABLE, CLAIMED, IN_PROGRESS, BLOCKED, REVIEW, TESTING, COMPLETED, FAILED. Leads send claims to Archie. COMPLETED rows move to docs/DONE.md (scripts/todo-prune.sh), so this file only lists open work.

| ID | Pri | State | Owner | Task |
|---|---|---|---|---|
| T005 | P1 | IN_PROGRESS | L04 | Physical memory manager and page tables (0.0.2). Merged 2026-11-28 (agent/L04-queue3): pmm, map, aspace, copy, kstack, heap, mmio, NX, PAT in QEMU, 197 selftest PASS, 0 FAIL. Gaps: mm failure path, SMP and TLB shootdown, real hardware |
| T006 | P1 | IN_PROGRESS | L04 | IDT, exceptions, APIC and timer (0.0.2). Merged: GDT, IDT, exceptions, FPU, #PF fixup. LAPIC, IOAPIC, timer pass in QEMU behind AX_ARCH_ENABLE_INTERRUPTS=1 (default 0). HPET unwired, no SMP |
| T007 | P1 | CLAIMED | L03 | Interactive serial and framebuffer console (0.0.2) |
| T008 | P1 | IN_PROGRESS | L05 | Scheduler, threads and ELF loading (0.0.3). Scheduler, ring 3 and syscall selftests pass in QEMU per worker branch. Per-worker merges queued, exec needs T005 |
| T009 | P1 | IN_PROGRESS | L07 | VFS and first filesystems (tmpfs, FAT32, ISO 9660, ext4). Host-tested only, never run in a kernel. Staged merge after L05's ABI headers |
| T010 | P1 | IN_PROGRESS | L05 | Port musl libc and a first userspace with a shell. musl builds on host. Q93 approved by JJ, pin musl 1.2.6 |
| T011 | P2 | CLAIMED | L14 | Structured JSONL kernel log and dmesg interface |
| T012 | P2 | CLAIMED | L12 | Package manager design and logging, stable and dev channels |
| T013 | P2 | CLAIMED | L14 | Architecture isolation layer for x86-64, AArch64 and i686 |
| T014 | P2 | CLAIMED | L10 | Linux syscall compatibility plan with executable tests |
| T015 | P2 | CLAIMED | L09 | Installer design: partitioning, multiboot safety, never erase without authorization |
| T017 | P3 | CLAIMED | L14 | Review the new docs (ARCHITECTURE, TARGET, PHILOSOPHY) and propose corrections to Archie |
| T019 | P4 | CLAIMED | L15 | Cross architecture executable translation research |
| T020 | P1 | CLAIMED | L16 | Kernel random number generator and entropy source, needed for AT_RANDOM and stack protection (requested by L05-W13) |
| T021 | P1 | CLAIMED | L07 | tty layer: struct tty, termios, winsize, line discipline, pty pair, console binding (needs T007) |
| T022 | P1 | CLAIMED | L01 | PCI and PCIe enumeration, config space accessors, BAR assignment and uncached MMIO accessors (needs T005 mapper). Requested by L07 for virtio-blk |
| T023 | P1 | CLAIMED | L11 | DMA allocator, zeroed physically contiguous memory with bus address, virt-to-phys, memory barriers, and a delay or wait primitive (needs T005) |
| T024 | P2 | CLAIMED | L01 | RTC and wall clock time source so ax_time_now stops returning 0 |
| T025 | P1 | CLAIMED | L05 | Signals (kill, rt_sigaction delivery, rt_sigsuspend, rt_sigreturn, WSTOPPED), process groups and sessions (setpgid, getpgid, setsid). No owner today. Requested by L05 for the interactive shell |
| T026 | P1 | CLAIMED | L14 | License review pack: review the syscall exception draft (LICENSES/Axiovarn-syscall-exception-DRAFT.txt), propose SPDX or AdditionRef form, list LGPL relinking obligations, audit third_party and imported code for compatibility. Output goes to Archie for JJ, Atlas and legal review |
| T027 | P2 | AVAILABLE | | SPDX header sweep for original files, one PR per directory owner, after the exception is adopted. Interim: add the plain identifier (GPL-3.0-only, LGPL-3.0-only, MIT) to new files |
| T028 | P2 | CLAIMED | L13 | AI subsystem design: disabled, assistant, integrated and autonomous modes, toggle mechanism, ordinary OS independence, userspace inference |
| T029 | P2 | PROPOSED | Atlas | Kernel interfaces blocking a Wayland desktop and Linux compat (from L15 T018): AF_UNIX with SCM_RIGHTS, epoll, eventfd, timerfd, signalfd, memfd, inotify, DRM/KMS and evdev. Needs Atlas and JJ decision on native versus Linux-compatible interfaces |
| T030 | P2 | PROPOSED | Atlas | Capability model, IOMMU, Unix sockets with peer credentials, file-change notification, trusted input path and secure attention key, snapshot service (from L13 T028 AI design) |
