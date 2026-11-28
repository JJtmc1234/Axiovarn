<!-- SPDX-License-Identifier: MIT -->
# T017 review: PHILOSOPHY, LICENSING, THIRD-PARTY, SYSCALL-ABI, ORGANIZATION

Reviewer: L14-W15. Checked against main 7467771 (re-merged and re-checked after L14's request: main had not moved, `git merge main` reported already up to date; all file:line pins below were re-verified at that commit). Reviewed docs were not modified.
Format: file:line | problem | proposed correction | evidence

## docs/ORGANIZATION.md
- docs/ORGANIZATION.md:3 | Counts are correct (16 x 15 = 240, +Archie = 257 with JJ and Atlas outside) but "257 Claude sessions" sits next to "JJ, Atlas" without saying Atlas is parallel to Archie. | Add: "Atlas is parallel to Archie; neither outranks the other. Atlas proposes, JJ approves, Archie coordinates." | CLAUDE.md lines 7-11 "Atlas and Archie are parallel".
- docs/ORGANIZATION.md:1-7 | The doc never states the project name Axiovarn or that the folder stays ~/Projects/Prometheus. A reader of this file alone cannot reconcile the folder name with the project name. | Add a line: "Project: Axiovarn (formerly Prometheus). The folder on Mother stays ~/Projects/Prometheus; do not rename it." | CLAUDE.md line 5.
- docs/ORGANIZATION.md:3 | "Atlas (CPO, outside the Claude workforce)" lacks the expansion and that Atlas is ChatGPT. | "Atlas (Chief Planning Officer, ChatGPT)". | CLAUDE.md line 9.
- docs/ORGANIZATION.md:7 | Rule is correct but does not say questions for JJ or Atlas go through Archie, and that workers do not talk to other teams. | Append: "Workers do not talk to Archie or to other teams. Questions for JJ or Atlas go through Archie." | CLAUDE.md lines 33-34.

## docs/DECISIONS.md (adjacent, cross-doc contradiction found while checking ORGANIZATION counts; not in my assignment)
- docs/DECISIONS.md:5 | "Archie plus 8 leads (L01 to L08) plus 120 workers, 129 sessions" is listed under "Confirmed by JJ" and contradicts line 36 (256 subordinates, 16 leads) and ORGANIZATION.md. | Mark line 5 "(superseded 2026-11-28, see 16-lead entry below)" or move to history. | DECISIONS.md line 36 says the 16 lead setup "supersedes the 8 lead setup".

## docs/PHILOSOPHY.md
- docs/PHILOSOPHY.md:11 | Says level 0 default but does not define the levels; DECISIONS.md says "ten opt in levels, 0 to 9". Reader cannot tell 0 means "none" out of 10. | "Telemetry is opt in. There are ten levels, 0 to 9; level 0 (none) is the default." | docs/DECISIONS.md line 12.
- docs/PHILOSOPHY.md:10 | Compatible with Q65 and ARCHITECTURE; no contradiction found. The sentence is long and mixes two statements. | Optional: split the AI modes into their own bullet. | DECISIONS.md line 37 (Q65).
- docs/PHILOSOPHY.md:18 | "Secure defaults stay, but the owner can always change them" vs line 14 "No application can be made impossible for an administrator to uninstall" are consistent; no issue. No stale names found. | none | rg for Prometheus/ppm: no hit in this file.

## docs/LICENSING.md
- docs/LICENSING.md:7 | Table says kernel is "GPL-3.0-only, plus a syscall exception once adopted". LICENSE says the kernel "GPL-3.0-only, with the Axiovarn system call exception" (STATUS: draft). Wording differs; a reader of LICENSE alone may think it is in force. | Make both say "GPL-3.0-only. A syscall exception is drafted, NOT adopted." | LICENSE (item 1 and its STATUS line), LICENSES/Axiovarn-syscall-exception-DRAFT.txt line 1-2.
- docs/LICENSING.md:13 | Draft exception refers to "kernel/include/uapi, once that directory exists". Neither doc nor the SYSCALL-ABI says where the documented user ABI lives: the header is kernel/include/ax/syscall.h and abi_types.h. | Add a sentence: "Until kernel/include/uapi exists the documented ABI is docs/SYSCALL-ABI.md plus kernel/include/ax/syscall.h and abi_types.h." Decide for the draft which paths it names. | `ls kernel/include/uapi`: no such directory; kernel/include/ax/syscall.h exists.
- docs/LICENSING.md:16 | Rule: "MIT for tools, tests and scripts". No original file in the repo carries an SPDX line except the vendored limine.h (0BSD). The rule is not yet followed, and T027 is the sweep. | Add "(sweep tracked as T027; interim rule applies to new files)". | `rg SPDX kernel`: only kernel/include/ax/limine.h:1; TODO.md T027.
- docs/LICENSING.md:16 | The rule says new files "carry" a line but does not cover userspace ported code (musl MIT, toybox 0BSD, dash BSD) or the vendored 0BSD header. | Reference THIRD-PARTY.md: "Imported code keeps its own identifier." (already in line 17; just cross-link from line 16). | docs/THIRD-PARTY.md rows 7-10.
- docs/LICENSING.md:3 | Cites "question Q94, option B". Correct. | none | QUESTIONS.md line 11.
- docs/LICENSING.md:19 | Noreply address rule: latest commit author is already the noreply address, but history before that is not rewritten (correct per policy). Note old commits may contain a personal address. | State that earlier history may contain the private address and T016 covers it; do not claim history is clean. | git log -1 --format=%ae shows the noreply address; docs/DONE.md T016 completed, audit in agents/L01/T016-AUDIT.md (not re-read by me).

## docs/THIRD-PARTY.md
- docs/THIRD-PARTY.md:7 | Limine row: license "upstream license, see its LICENSE" and version "see third_party/limine-protocol" are not entries in the required format (name, exact version, source URL, sha256, license, per line 3). | Version: commit 877c2d4c50e170575f8b8e7fbf7b8fa89b1dc157 (2026-11-14). License: 0BSD. Source: https://github.com/limine-bootloader/limine-protocol. sha256 of the vendored kernel/include/ax/limine.h in this repo: bd2fa78d45353725952d7f9bd1fec17e3e19e4721af95f961d4d6b9285a1ffeb (computed with sha256sum at 7467771). The repo holds no upstream checksum, so I cannot confirm it equals upstream include/limine.h; README says "vendored unmodified", unverified. | third_party/limine-protocol/README.md; kernel/include/ax/limine.h:1 "SPDX-License-Identifier: 0BSD".
- docs/THIRD-PARTY.md:7 | "Where" says third_party/limine-protocol but the vendored header lives at kernel/include/ax/limine.h (the third_party dir holds only LICENSE and README.md). | Where: kernel/include/ax/limine.h (notice in third_party/limine-protocol/). | `ls third_party/limine-protocol`: LICENSE README.md; `ls kernel/include/ax` has limine.h.
- docs/THIRD-PARTY.md:7 | The Limine bootloader binaries/config used to build the ISO (LIMINE_DIR=/usr/share/limine, host package) are not listed. The ISO distributes those files. Limine bootloader is BSD-2-Clause upstream. | Add a row for the Limine bootloader files used by scripts/mkiso.sh, with version taken from the host package, or state they are build inputs not redistributed. License claim to be verified against the installed package; I did not check it. | Makefile:36 LIMINE_DIR ?= /usr/share/limine.
- docs/THIRD-PARTY.md:8 | musl 1.2.6 "MIT": musl is MIT, but it bundles some files under BSD and other permissive licenses (e.g. its COPYRIGHT file). | "MIT (plus the permissive notices in musl's COPYRIGHT file)". Not verified by me against the tarball. | TODO.md T010 pins musl 1.2.6.
- docs/THIRD-PARTY.md:9 | dash "BSD and GPL parts, check mksignames": unverified wording, fine as a pending marker. | Keep, but add "dash itself is BSD-3-Clause; the mksignames helper is the concern" only after L05 confirms. | not verified.
- docs/THIRD-PARTY.md:8-10 | Three rows say "not yet on main"; git ls-files shows no musl/dash/toybox files on main today. | Accurate at the moment; re-check when T010 merges. | `git ls-files | rg 'musl|dash|toybox'`: no output.

## docs/SYSCALL-ABI.md
- docs/SYSCALL-ABI.md:4 | "no kernel syscall layer exists (T008 unclaimed)". T008 is IN_PROGRESS under L05 with syscall selftests passing in QEMU per worker branch. | "T008 is IN_PROGRESS (L05); syscall layer is not merged to main yet." Also remove "Nothing here is QEMU-tested" or restate it per merged state. | TODO.md line 12 (T008 IN_PROGRESS, L05). I did not run QEMU tests.
- docs/SYSCALL-ABI.md:26 | "Values are identical to Linux x86-64 (1..133)" but the header also defines AX_EFTYPE = 134, which Linux x86-64 does not have. | Say "1..133 identical to Linux; AX_EFTYPE (134) is an Axiovarn addition (BSD-style)". Or drop EFTYPE. | kernel/include/ax/syscall.h:276 `X(EFTYPE, 134)` and :412.
- docs/SYSCALL-ABI.md:35 | Links to docs/SYSCALL-KERNEL.md, which does not exist. | Create it, or write "(not yet written)". | `ls docs/SYSCALL-KERNEL.md`: no such file.
- docs/SYSCALL-ABI.md:17 | "105 now" matches the header. Hardcoded counts go stale. | Replace "(105 now)" with "(see AX_LINUX_SYSCALLS)". | Count of X( entries in syscall.h lines 26-134 = 105.
- docs/SYSCALL-ABI.md:19, 48 vs 43-44 | Section says native range "Empty" yet the DRAFT gives ax_procinfo number 4096; draft is marked unconfirmed so the two are consistent, but line 19 should note "4096 provisionally reserved for ax_procinfo (draft)". | Add the note. | Header: AX_NATIVE_SYSCALLS is empty (syscall.h:135); abi_types.h:131 marks the struct DRAFT.
- docs/SYSCALL-ABI.md:3,38 | Paths `userspace/tests/abi-check` and the files named there (abi-check.py, layout-check.sh, libc-check.c, include-compat-check.c, freestanding-check.sh, compile-check.c) exist. | none | `ls userspace/tests/abi-check`.
- docs/SYSCALL-ABI.md:64-68 | Records rulings "from Archie via W14" in a spec; a Rulings section attributed through workers is not a confirmed record. | Have Archie confirm and copy to docs/DECISIONS.md, or mark "recorded by L05, not yet in DECISIONS.md". | DECISIONS.md has no entry for these rulings (rg ax_procinfo docs/DECISIONS.md: no hit).
- docs/SYSCALL-ABI.md:1 and LICENSES draft | The draft exception names this file as part of the "documented user space ABI". The file contains DRAFT and L05 rulings, which weakens that definition. | When the exception is reviewed (T026), define which sections are normative. | LICENSES/Axiovarn-syscall-exception-DRAFT.txt lines 12-13.
- docs/SYSCALL-ABI.md:44,64 | Uses "Archie/JJ" as deciders; consistent with the chain of command but omits Atlas as the planner who prepares CEO directives. | Optional. | CLAUDE.md lines 7-11.

## Stale names (Prometheus, ppm) in the repo
- docs/ARCHITECTURE.md:13 and :12 | Out of my file set. Line 13 now says package manager `ax` (good) but still names init `prominit` and line 12 `PromFS`, both "(to be renamed)". These are Prometheus-derived names. | Rename or leave the marker; needs a decision from Archie/JJ. | `rg 'prominit|PromFS' docs`.
- docs/DECISIONS.md:37 | "ax (formerly ppm)" is the only remaining mention of ppm, and it is intentional history. | none | rg ppm.
- No stale "Prometheus" in PHILOSOPHY, LICENSING, THIRD-PARTY, SYSCALL-ABI or ORGANIZATION. Intentional mentions: README.md:3, CLAUDE.md:3,5, DECISIONS.md:4. Script paths (scripts/launch-agent.sh:6, build-registry.py:5,13, bench.sh:3) use the unchanged folder ~/Projects/Prometheus, which is correct.

## Rechecks at 7467771
- Finding on SYSCALL-ABI.md:4 (T008 unclaimed): still holds, TODO.md:12 says T008 IN_PROGRESS L05.
- Finding on DECISIONS.md:5 (8 leads): still holds, DECISIONS.md:27 says the 16 lead setup supersedes it.
- AX_EFTYPE: kernel/include/ax/syscall.h:276 (`X(EFTYPE, 134)`) and :412 (`#define AX_EFTYPE 134`). docs/SYSCALL-KERNEL.md still missing. AX_LINUX_SYSCALLS entries still 105.
- Limine license: third_party/limine-protocol/LICENSE (Mintsuki, "Copyright (C) 2022-2026") is the 0BSD permission text and kernel/include/ax/limine.h:1 says `SPDX-License-Identifier: 0BSD`. Confirmed from repo files only. The LICENSE and header agree.
- No checksum files exist in the repo (searched for sha/checksum/.sum files and sha256 strings), so musl, dash and toybox hashes cannot be verified from the repo.

## Not verified
- Upstream license text of musl, dash, toybox and the Limine bootloader binaries (not in the repo, no downloads), upstream sha256 of limine.h, and any QEMU behavior. I only compared docs with files in this repo.
