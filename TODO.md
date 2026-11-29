# TODO (Archie is the only writer)

States: AVAILABLE, CLAIMED, IN_PROGRESS, BLOCKED, REVIEW, TESTING, COMPLETED, FAILED. Leads send claims to Archie. COMPLETED rows move to docs/DONE.md (scripts/todo-prune.sh), so this file only lists open work.

| ID | Pri | State | Owner | Task |
|---|---|---|---|---|
| T005 | P1 | IN_PROGRESS | L04 | Physical memory manager and page tables (0.0.2). Merged 2026-11-28 (agent/L04-queue3): pmm, map, aspace, copy, kstack, heap, mmio, NX, PAT in QEMU, 197 selftest PASS, 0 FAIL. Gaps: mm failure path, SMP and TLB shootdown, real hardware |
| T006 | P1 | IN_PROGRESS | L04 | IDT, exceptions, APIC and timer (0.0.2). Merged: GDT, IDT, exceptions, FPU, #PF fixup. LAPIC, IOAPIC, timer pass in QEMU behind AX_ARCH_ENABLE_INTERRUPTS=1 (default 0). HPET unwired, no SMP |
| T007 | P1 | REVIEW | L03 | Interactive serial and framebuffer console (0.0.2) |
| T008 | P1 | IN_PROGRESS | L05 | Scheduler, threads and ELF loading (0.0.3). Scheduler, ring 3 and syscall selftests pass in QEMU per worker branch. Per-worker merges queued, exec needs T005 |
| T009 | P1 | IN_PROGRESS | L07 | VFS and first filesystems (tmpfs, FAT32, ISO 9660, ext4). Host-tested only, never run in a kernel. Staged merge after L05's ABI headers |
| T010 | P1 | IN_PROGRESS | L05 | Port musl libc and a first userspace with a shell. musl builds on host. Q93 approved by JJ, pin musl 1.2.6 |
| T011 | P2 | REVIEW | L14 | Structured JSONL kernel log and dmesg interface |
| T012 | P2 | REVIEW | L12 | Package manager design and logging, stable and dev channels |
| T013 | P2 | CLAIMED | L14 | Architecture isolation layer for x86-64, AArch64 and i686 |
| T014 | P2 | CLAIMED | L10 | Linux syscall compatibility plan with executable tests |
| T015 | P2 | REVIEW | L09 | Installer design: partitioning, multiboot safety, never erase without authorization |
| T017 | P3 | CLAIMED | L14 | Review the new docs (ARCHITECTURE, TARGET, PHILOSOPHY) and propose corrections to Archie |
| T020 | P1 | REVIEW | L16 | Kernel random number generator and entropy source, needed for AT_RANDOM and stack protection (requested by L05-W13) |
| T021 | P1 | CLAIMED | L07 | tty layer: struct tty, termios, winsize, line discipline, pty pair, console binding (needs T007) |
| T022 | P1 | REVIEW | L01 | PCI and PCIe enumeration, config space accessors, BAR assignment and uncached MMIO accessors (needs T005 mapper). Requested by L07 for virtio-blk |
| T023 | P1 | REVIEW | L11 | DMA allocator, zeroed physically contiguous memory with bus address, virt-to-phys, memory barriers, and a delay or wait primitive (needs T005) |
| T024 | P2 | REVIEW | L01 | RTC and wall clock time source so ax_time_now stops returning 0 |
| T025 | P1 | CLAIMED | L05 | Signals (kill, rt_sigaction delivery, rt_sigsuspend, rt_sigreturn, WSTOPPED), process groups and sessions (setpgid, getpgid, setsid). No owner today. Requested by L05 for the interactive shell |
| T026 | P1 | CLAIMED | L14 | License review pack: review the syscall exception draft (LICENSES/Axiovarn-syscall-exception-DRAFT.txt), propose SPDX or AdditionRef form, list LGPL relinking obligations, audit third_party and imported code for compatibility. Output goes to Archie for JJ, Atlas and legal review |
| T027 | P2 | REVIEW | L15 | SPDX header sweep for original files, one PR per directory owner, after the exception is adopted. Interim: add the plain identifier (GPL-3.0-only, LGPL-3.0-only, MIT) to new files |
| T028 | P2 | REVIEW | L13 | AI subsystem design: disabled, assistant, integrated and autonomous modes, toggle mechanism, ordinary OS independence, userspace inference |
| T029 | P2 | PROPOSED | Atlas | Kernel interfaces blocking a Wayland desktop and Linux compat (from L15 T018): AF_UNIX with SCM_RIGHTS, epoll, eventfd, timerfd, signalfd, memfd, inotify, DRM/KMS and evdev. Needs Atlas and JJ decision on native versus Linux-compatible interfaces |
| T030 | P2 | PROPOSED | Atlas | Capability model, IOMMU, Unix sockets with peer credentials, file-change notification, trusted input path and secure attention key, snapshot service (from L13 T028 AI design) |
| T031 | P1 | CLAIMED | L01 | ACPI power (S5 shutdown, reboot, power button) and USB xHCI host controller stage 1 (enumerate ports and devices, no class drivers), over T022 PCI and T023 DMA. Assigned by Archie 2026-11-28 on JJ's directive, derived from ROADMAP 0.2 and 0.3, pending Atlas review |
| T032 | P1 | CLAIMED | L11 | virtio common layer (virtqueue, feature negotiation over PCI T022 and DMA T023) and the virtio-net driver. Share ONE virtqueue implementation with L07-W03's virtio-blk (coordinate with L07 first). ROADMAP 0.2 networking |
| T033 | P1 | CLAIMED | L10 | Socket layer stage 1: socketpair and AF_UNIX stream and datagram with SCM_RIGHTS, syscall wiring and executable Linux-compat tests (first slice of T029, needed by tty, shells and Wayland later) |
| T034 | P1 | CLAIMED | L04 | SMP bring-up: AP start via INIT/SIPI, per-CPU data, TLB shootdown IPIs, spinlock audit, LAPIC timer calibration, all behind a flag and tested in QEMU -smp 2 and 4. Verify what already exists on main before starting; also W^X and NX audit and a KASLR design note |
| T035 | P1 | CLAIMED | L03 | Input subsystem: keyboard and mouse event layer (evdev style), PS/2 mouse, keymap tables, wired to the console input claim together with L07's tty (T021); USB HID after T031 xHCI |
| T036 | P2 | CLAIMED | L02 | Release pipeline per ROADMAP: versioned ISO names (0.0.x-dev.N), SHA-256, git commit, build config, test results, known limitations, release notes, `make release`, reproducible-build check |
| T037 | P2 | CLAIMED | L08 | Test gate and flake hunter: make test matrix (BIOS and UEFI, KVM and TCG, -smp 1, 2, 4, several RAM sizes, N repeats for the UEFI stall), flake tracker, lint that every QEMU runner checks QEMU's exit code (the false-PASS lesson), L08's virtio-blk case key |
| T038 | P2 | CLAIMED | L09 | Installer prototype stage 1 (T015 design): install into a disk IMAGE FILE under QEMU virtio-blk (GPT, ESP, Limine, rootfs), host and QEMU tests. NEVER a physical disk |
| T039 | P2 | CLAIMED | L12 | ax package manager phase 1 implementation (T012 design): archive format, signature verification, local repository install into a rootfs directory, stable and dev channels, JSONL log; host tested. Root and official key policy still needs JJ's authorization |
| T040 | P2 | COMPLETED | L13 | AI subsystem phase 0 (T028 design): toggle framework and config (off by default), `axai` userspace service skeleton, model store layout, no kernel dependency, tests proving the OS works with AI off, no network calls |
| T041 | P2 | CLAIMED | L14 | AArch64 bring-up proof (T013 phase 1): arch layer split and a boot to a serial banner under qemu-system-aarch64 virt via DTB, kept out of the default x86-64 build |
| T042 | P2 | CLAIMED | L16 | Security hardening: crypto library (SHA-256, SHA-512, Ed25519 verify, ChaCha20-Poly1305; upstream licences with notices), kernel stack-protector canary from the RNG, KASLR design, and a policy proposal for flipping AX_SYSCALL_BOOT and exec's unseeded-RNG behaviour (JJ decides) |
| T043 | P0 | CLAIMED | L06 | FIRST USERSPACE BOOT (ROADMAP 0.0.3): kernel boots, mounts the initramfs (L07 stage 3a), execs /init (L05 exec and musl) in ring 3, init prints a line on serial and runs a shell command. Integration owner L06 with L05, L07, L03. Needs the AX_SYSCALL_BOOT, AX_SCHED_BOOT and AX_CONSOLE_START flags decided; QEMU exit code and a negative control required |

## T044 futex and threads in proc (P1, owner L05, added by Archie 2026-11-28)
State AVAILABLE. Depends on T043 merged, T025 design review, L04 spinlock and percpu, L07 docs/fs/VFS-LOCKING.md. Today futex is ENOSYS and the proc adapter rejects every clone flag beyond VM|FILES, so musl pthread_create fails. First deliverable is a design note (clone flags CLONE_THREAD/SIGHAND/SETTLS/PARENT_SETTID/CHILD_CLEARTID/FS, FUTEX_WAIT/WAKE PRIVATE only for stage 1, timeouts, error table, SMP lock rules, wait primitive that hands the lock across the switch). No code before the note is merged.

## T045 spawn-compat (P1, owner L05, added by Archie 2026-11-28)
State AVAILABLE. musl posix_spawn, system() and popen() use clone(CLONE_VM|CLONE_VFORK|SIGCHLD = 0x4111) and wait4 __WCLONE; the proc adapter rejects both with EINVAL today. Small step ahead of T044: VM|VFORK|SIGCHLD plus __WCLONE, own QEMU or host-oracle evidence. Design note first, no code before it is merged.
| T046 | P1 | CLAIMED | L13 | AI phase 1, userspace only: aimoded, /ai/control/stop kill path, audit log, aictl expansion. Delivered 30ea2501, host-tested only, queued |
| T047 | P0 | CLAIMED | L05 | PROTOTYPE M2/M3 fork-exec-wait slice: init -> mini proc fork+execve+wait4 of a static hello from the cpio over an INTERIM cpio-backed open/read/fstat shim, QEMU headless, negative control |
| T048 | P0 | CLAIMED | L04 | PROTOTYPE per-process user VM: kernel/mm/uvm.c brk/mmap/munmap (anonymous), region bookkeeping, eager clone for fork, host tests then QEMU ring-3 test. Interface agreed with L05 first |
| T049 | P0 | CLAIMED | L03 | PROTOTYPE serial tty bridge acceptance test (types "echo hi" into serial, program read(0) sees it) plus polling serial RX hook, M5 target |
| T050 | P0 | CLAIMED | L08 | PROTOTYPE serial-input harness keys (serial_input, serial_input_text, input_after, input_delay_ms, input_control) for tests/boot; split fast gate / slow gate for parallel verification |
| T051 | P0 | CLAIMED | L07 | PROTOTYPE M1 kernel-only fs test: ax_fs_boot_m1 (AX_ROOTFS_BOOT, default OFF), tmpfs root, initramfs unpack, list and cat on serial; then /dev/console and stripped tty (polling) |
| T052 | P0 | CLAIMED | L02 | PROTOTYPE ISO pipeline: make proto-iso builds init, dash, toybox into an uncompressed newc cpio and the ISO; one command from clean tree; reproducible check |
| T053 | P0 | CLAIMED | L10 | PROTOTYPE syscall acceptance programs: static ring-3 programs each exercising one syscall dash or ls needs (23+ list from L05), PASS/FAIL on serial, run in QEMU as backends land |
| T054 | P1 | CLAIMED | L09 | PROTOTYPE guest-test debt matrix: every host-tested subsystem listed with its guest test status (none / QEMU-TESTED), prototype gate runner M1..M5 |
| T055 | P1 | CLAIMED | L11 | Persistent storage: virtio-blk kernel driver on ax_vq_* with QEMU read/write test on a scratch image file (never a physical disk) |
| T056 | P1 | CLAIMED | L15 | Prototype ISO licence notices: THIRD-PARTY and notices for dash, toybox, musl in the ISO; website draft W08 delivered a77fe06d (not published) |
| T057 | P0 | CLAIMED | L01 | PROTOTYPE USB HID boot keyboard producer over xHCI into the console input claim (own ring AX_CONIN_USB, usage to byte table), QEMU test with qemu-xhci + usb-kbd via QMP sendkey, negative control |
| T058 | P0 | CLAIMED | L05 | PROTOTYPE regs stage 2: dispatcher and proc adapters take the real ax_user_regs frame (fork child return value through it); design note first (W10 dispatcher, W11 proc) |
| T059 | P0 | CLAIMED | L13 | PROTOTYPE expect driver: tests/boot/axv_expect.py Session API and `axv_expect run <case>` CLI over the serial console (feed lines, match output, timeouts, fail-closed, exit 0/1/2/77), M1..M5 cases; interface agreed with L08 T050 and L09 gate runner |
