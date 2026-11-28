# Decisions

## Confirmed by JJ
- 2026-11-28 Project renamed from Prometheus to Axiovarn. Trademark clearance pending. History, worktrees and sessions preserved.
- 2026-11-28 Workforce is Archie plus 8 leads (L01 to L08) plus 120 workers (15 per lead), 129 sessions. The earlier 256 agent plan overloaded Mother.
- 2026-11-28 Atlas (ChatGPT) is Chief Planning Officer. Parallel to Archie. Atlas proposes, JJ approves, Archie executes. JJ is the message bridge.
- 2026-11-28 Workers talk to their lead and siblings, not to Archie.
- 2026-11-28 Agent terminals use a Foot server. The progress-bar plugin is disabled in agent sessions because its lsof scans made load reach about 3000 at 100+ sessions.
- 2026-11-28 Axiovarn aims to be a consumer-ready general purpose OS. Release gates 0.0.1 to 1.0 are in ROADMAP.md.
- 2026-11-28 Principles in PHILOSOPHY.md. Telemetry has ten opt in levels, 0 to 9, default 0.
- Architecture in ARCHITECTURE.md. Licensing is provisional: kernel GPLv3, libraries LGPLv3, tools MIT.
- Mother is a dev host. All OS tests run in QEMU/KVM.

## Open (in QUESTIONS.md)
- 65 System level AI integration architecture.
- 79 Independent package repository authority.
- 91 Live updates, service restarts and reboot strategy.

## Significant engineering assignments
Recorded here by Archie as they are made.

- 2026-11-28 Claim draw 1, seed 1795888997 (details in agents/draw-1.json). Per task, one random pick among the claiming leads who had not yet won. Won: T001 L06, T002 L02, T003 L01, T004 L08. The four leads who lost took P1 tasks by a second draw, honoring stated interest: T006 L04, T007 L03, T009 L07, T010 L05. T005 and T008 stay AVAILABLE.

- 2026-11-28 Kernel source layout, ruled by Archie on a proposal from L06, L07 and L08. Each unit lives in kernel/<subdir>/ (arch, mm, sched, fs, net, modules and others as needed) with its own Makefile.inc. Objects go into build/. Shared interfaces live in kernel/include/ax/ (alloc.h and log.h first). L06 owns the boot protocol and kernel entry. L02 owns the top level Makefile that includes each Makefile.inc.
- 2026-11-28 Serial test marker format, proposed by L08 and approved by Archie: one line each on the serial console: `AXV-TEST BEGIN <suite>`, then per case `AXV-TEST PASS|FAIL|SKIP <suite>.<case>`, then `AXV-TEST END <suite> pass=<n> fail=<n> skip=<n>`. The L08 harness parses these. Every test suite must use it.
- 2026-11-28 T008 (scheduler, threads and ELF loading) assigned to L05 on request. No competing claim. L05 already owns T010 and produces the syscall ABI and ELF contract that T008 needs. T005 (memory manager) is still unassigned and T008 depends on it.
- 2026-11-28 JJ expanded the workforce to 256 subordinates: 16 leads (L01 to L16) with 15 workers each. This supersedes the 8 lead setup. The earlier overload was caused by the progress-bar plugin, not by agent count, and is fixed. The launcher has a load guard that pauses at load 30. Measured at 128 agents: 43.5 GB RAM and 376 percent CPU in total.
- 2026-11-28 Integration 1. Merged agent/L06 (T001) and agent/L01 (T003) into main. Archie rebuilt and booted the merged tree in QEMU: kernel builds with clang and ld.lld, a 4.3 MB hybrid ISO boots under UEFI/OVMF with KVM and under BIOS/SeaBIOS and prints `Axiovarn kernel booted`. T001 is in REVIEW until the W07 smoke test and the make integration land. T003 verified: 2 TiB sparse qcow2 at /home/jj/vms/Axiovarn-DEV-001, check clean.
- 2026-11-28 Allocator names, ruled by Archie on a question from L05 and L06. kernel/include/ax/alloc.h keeps ax_alloc and ax_free (zeroed memory) as the canonical names. T005 implements those. ax_kzalloc and ax_kfree may exist only as thin aliases. L07 and L05 code uses the canonical names.
- 2026-11-28 New task T021, tty layer (struct tty, termios, winsize, line discipline, pty pair, console binding), claimed by L07 with L07-W10 as owner, on top of L03's console (T007). Found as a gap by L07: T010 needs a real tty.
- 2026-11-28 Integration 2. Merged agent/L06 (base revision 4, boot.h, printk, debug exit, smoke test) and agent/L01 (launch.sh headless) into main. run-qemu.sh now always passes -display none after a GUI window stole JJ's focus. Agent sessions start with core dumps off after deliberate test crashes spammed crash notifications.
- 2026-11-28 Integration 3. Merged agent/L04-slice1 (T006 slice 1: GDT, IDT, exceptions, interrupts compiled out behind AX_ARCH_ENABLE_INTERRUPTS=0). Archie built and booted the merged tree: banner prints. Note main.c does not call arch_init yet, so the slice is not exercised at runtime. New tasks T022 PCI, T023 DMA and T024 RTC added from L07's virtio-blk needs.
- 2026-11-28 Q93 answered by JJ: option A. Agents may configure and build pinned source tarballs (musl, dash, toybox and similar) after the sha256 is verified, in unprivileged scratch directories, no sudo. Scratch dirs may come from mktemp, but use `mktemp -d -p ~/.cache/axiovarn/<id>` because /tmp is RAM-backed. Reported to Archie as 'yes, (if needed they can mktemp)', which I read as answering Q93.
- 2026-11-28 Integration 4. Merged agent/L06 5919c56 (arch_init call in kmain, boot suite AX_BOOT_TEST with debug-exit, hardened run-qemu.sh). Archie booted the merged tree: default ISO banner and smoke pass, boot-suite ISO passes 7 of 7 in UEFI and BIOS with exit status 33. The 150 CPU burners were L08-W03's stress script, now killed.
- 2026-11-28 Integration 5. Merged agent/L02 (T002 Makefile, Kconfig, make test, check-make 14 files pass, make test is a banner check until axv-test lands) and agent/L05-W01-merge (syscall ABI headers, host-tested only). Archie built and booted both. ABI ownership: abi_types.h is the source of truth for struct ax_stat and AX_O_*.
- 2026-11-28 Integration 6. Merged agent/L05-W08-merge (scheduler, context switch, selftests) and ax/time_now.h (header only). Archie booted the default ISO and ran tests/qemu/sched.sh: END sched pass=20 fail=0, exit 33. New task T025 signals and process groups, T024 claimed by L01. ax_time_now is owned by L04 (header), the RTC code exposes ax_rtc_read_unix, L04 binds them.
- 2026-11-28 CEO directive resolving Q65, Q79, Q91, Q93 and Q94 (prepared by Atlas). Q65: AI is a fundamental but fully toggleable subsystem with modes disabled, assistant, integrated and autonomous. Disabling it must not impair ordinary OS functions, and inference need not be in the kernel. Q79: official repositories (core, extra, testing) plus independent third-party repositories, configurable trust and signature verification. The package manager is `ax` (formerly `ppm`). Q91: component updates with service restarts first, live kernel patching later, never force updates or reboots, preserve configuration, pins and recovery snapshots. Q93: option A as recorded above, plus build logs are kept and the classifier is never circumvented. Q94: option B mixed licensing, see docs/LICENSING.md. History is preserved, no rewrite without CEO authorization, future commits use the GitHub noreply address.
- 2026-11-28 Correction by JJ. The earlier severe overload of Mother was caused by the progress-bar plugin, not by the terminal emulator. Foot stays the selected terminal. The improvement must not be attributed to the terminal switch. The Foot versus Alacritty benchmark was never run.
