<!-- SPDX-License-Identifier: MIT -->
# Userspace (T010) status

Maintained by L05-W15 (QA). Levels: HOST-TESTED (I ran it on Mother's host, output reproduced), QEMU-TESTED (QEMU serial log), NOT TESTED.
Nothing in userspace is QEMU-TESTED: no pushed kernel branch can exec a userspace binary yet (the only ring 3 run is a scratch overlay, see SCHED-STATUS.md).
Method: fresh `git worktree add --detach` on the exact commit, overlays only in scratch under a private scratch directory of the QA worker, delete after. Review 4: 2026-11-28.
Identity info line for every branch: author emails other than the GitHub noreply address exist (integ@local, scratch@local, w15@local); no history rewrite without CEO authorization. See "Open findings".

## musl (T010)
- Pin: musl 1.2.6, source commit/tag pin e85ab4a. `userspace/musl/fetch.sh` verifies sha256, sha512 and the GPG signature (key 836489290BB6B70F99FFDA0556BCDB593020450F) before extracting.
- Build: `userspace/musl/build.sh` with clang `--target=x86_64-unknown-linux-musl`, J capped at min(nproc, 8). HOST-TESTED: two independent BUILD dirs give a byte-identical libc.a, sha256 `7eac7bd5f8faf695456c5c0cd3b80f79658f9a374f4aa8718eca1b7c53674f8b` (re-confirmed on W03-merge fcde3dd, W03-merge2 21a66ad, and from scratch trees for W05 and W06 reverifications).
- `check-abi.sh`: `ABI check OK: 105 syscalls match musl x86_64 numbers; register convention matches`.
- Merge order: W02-merge bc3309c first (owns fetch.sh, check-abi.sh, README.md, with SPDX MIT), then W03-merge2 21a66ad (adds only Makefile.inc, TOOLCHAIN.md, build.sh, agents/L05-W03). `git diff bc3309c..21a66ad` = those 5 files; merge-tree into main clean in both orders. W03-merge fcde3dd is superseded.
- SPDX info: userspace/musl/TOOLCHAIN.md has no SPDX line.

## Per-worker results (final tips)
| W | Deliverable | Tip | Level | What I ran and saw |
|---|---|---|---|---|
| W01 | Syscall ABI header, layouts, abi-check | merge6 1a75c1f4 (stack merge2 68cf615 > merge3 e186f50 > merge4 dd8b604 > merge5 afe266b > merge6) | HOST-TESTED | abi-check.py pass=23/0; layout-check pass=2, `--negative` pass=14 (each mutation caught by its own assertion); libc-check pass=6, negatives pass=8; freestanding 3/3; include-compat rc 0 both orders; compile-check and errno-internal-check -pedantic -Werror rc 0; run-all 3/0; kernel build 0 warnings. My negatives: MS_BIND 8192, MS_RELATIME changed, statfs f_bfree/f_bavail swapped, ERESTARTSYS 85, restart code in abi_types.h, ICANON, SIGTSTP: all caught. statfs: 120 bytes, offsets equal host glibc and kernel uapi. Values checked only against glibc (no kernel header here): AX_MNT_*, AX_UMOUNT_NOFOLLOW, AX_ST_*. ERESTART codes 512/513/514/516 are from W01's memory of Linux's internal errno.h; only non-collision verified. `ax_ksigaction` renamed `ax_sigaction`: no other users on main or any merge branch. |
| W02 | musl source pin, fetch.sh, check-abi.sh | merge bc3309c | HOST-TESTED | see musl section; 10 files, all under userspace/musl; scan clean |
| W03 | musl build.sh, Makefile.inc, TOOLCHAIN.md | merge2 21a66ad | HOST-TESTED | see musl section |
| W04 | LICENSES.md, upstream drafts | merge ea1f2821 (on 050e341) | docs only, reviewed | LICENSES.md (253 lines, Q94 reconciled), musl crypt_md5 draft. ea1f2821 replaced the ~/.gnupg wording; merge-tree clean; 050e341 keeps the old text in history |
| W05 | dash 0.5.12 shell | merge 44a4e13 (on a9debae) | HOST-TESTED | with W03's musl: `dash-0.5.12.tar.gz: OK`; sh = dash = 182,976 bytes, static, clang 23.1.3, sha256 `4f26be5c581c8c5e439c93b1dccc51936f33ecca225688720ac647e574c5abcc`; no glibc strings; no mksignames object in the binary; `test-host.sh` pass=16 fail=0 (uses host /usr/bin/busybox for externals). 44a4e13 vs a9debae is 4 SPDX comment lines |
| W06 | toybox, axps, rootfs build + verify | merge 466b626b (on ffb25bc) | HOST-TESTED | toybox 0.8.12 sha256 `6048d62d86c4b0d6b18441b09a9303d2a027b251059e67936b4348d349b3bb6e`, 116,232 bytes, static musl; axps `pass=11` against a MOCK kernel only (no real /proc); rootfs build both AXV_TEST_MODE values then standalone `verify.sh <image>`: OK 22 files (mode 0), OK 23 files (mode 1); negatives rc 1: toybox byte flip, mode mismatch, unlisted cpio entry, manifest or listing deleted. Not run: QEMU boot of the image. Branch has no kernel/sched/tests/preempt_test.c |
| W07 | tests (hello, argv_env, malloc_free, string, errno_test, stdio, axv-run-tests), syscall inventory | merge 7924bf2 | HOST-TESTED on musl (earlier review) | my rebuild against W03's libc.a: static, 0 glibc strings, all suites pass; W07-merge 7924bf2 not re-verified in review 4 |
| W08 (init) | PID 1 | init-merge 23e72c3 | HOST-TESTED | 19 PASS, builds against main's syscall.h |
| W12 | initramfs builder | superseded by W06's build.sh/verify.sh | HOST-TESTED earlier | mkrootfs.py with stub inputs; see W06 |

## glibc vs musl audit (requested by L05)
Method: `strings -a | rg -c 'GNU C Library|glibc|__memset_sse2_unaligned'`, `strings | rg -c musl`, `readelf -p .comment`.
- NOT musl (host glibc static builds): L05-W11/build/userspace/tests/{argv_env,errno,hello,malloc,stdio,string}: 856,744 to 1,000,688 bytes, 59 glibc hits, 0 musl, `.comment` GCC (GNU) 16.2.1. That directory has since been deleted by W11.
- musl: L05-W06/build/tests-musl/{argv_env,axv-run-tests,errno_test,hello,malloc_free,stdio,string} (36,816 to 80,472 bytes, 0 glibc hits, clang 23.1.3); L05-W07/userspace/tests/build-musl/ same seven names (31,056 to 71,808 bytes); my own rebuilds; dash and toybox.
- Wrongly worded statements found: tests/qemu/exec/run.sh and agents/L05-W13/STATE.md on W13's branch called W11's glibc binaries musl. Fixed in W13-merge 14501cd and later; run.sh now exits 65 on any ELF with glibc strings (reproduced: a fresh host glibc static hello gives 65, W06's musl hello passes the guard). No statement in this file, SCHED-STATUS.md or docs/evidence calls a glibc binary musl.

## W11 / kernel/proc: HOST-ONLY, NOT MERGEABLE yet
State (my results, 2026-11-28): host unit tests only (ASan+UBSan, fakes). With W10's syscall_dispatch.h overlaid: proc 154/0, proc_sched 22/0, proc_path 34/0 on W11-merge b142e5b (stale; W11's working tip is 2a139a8, not a merge branch). It does not compile or link into the kernel: `ax/syscall_dispatch.h` (W10) and `axfs/perm.h` (L07) are missing on main, and the process layer needs L07's cred and fd-table symbols (ax_cred_init_root, ax_cred_has_cap, ax_fdtable_set_owner, ax_fd_get_cloexec/flags, ax_fd_set_flags) plus T005's ax_kzalloc/ax_kfree-or-ax_alloc contract. No QEMU run exists. Do NOT merge b142e5b. L05 will have W11 build a fresh merge branch on main once the dispatcher round is in; I verify that one, not b142e5b.
proc: HOST-TESTED with overlay (proc 154, proc_sched 22, proc_path 34 on b142e5b + W10 30169bb; W11 2a139a8 reports 181+22+34), not linkable into the kernel on main.
Archie merges NO W11 branch now. Before a W11 merge: W10 (30169bb, rev8 7014532b) in main; L07's staged merge (axfs/perm.h and fs/sys backends); W12's ax_user_regs round; then W11 builds agent/L05-W11-merge2 on that main and it is verified as one unit (the kernel build must link, not only host targets). Earlier order:
 1. W01-merge6 (ABI headers) -> 2. W10-merge-rev8 7014532b (syscall_dispatch.h, handlers) -> 3. W12 usermode (ring 3 entry) -> 4. L07 perm/cred and fd-table (axfs/perm.h, fdtable) -> 5. T005 allocator contract (unassigned) -> 6. W11 fresh merge branch -> 7. W13 exec (also needs T005 paging/mm and L04 arch_init).

## Open findings for L05
1. Author emails: main and nearly every -merge branch carry non-noreply authors (integ@local, scratch@local from my own scratch `git config` calls earlier; w15@local and the shared .git/config `[user]` section written by another agent earlier that day). Options already sent: .mailmap, worktreeConfig, commit hook; no rewrite without CEO authorization.
2. W14's procinfo targets link only with weak fakes; those fakes do not change results, so they prove nothing about credentials or fd flags (README now says so).
3. verify.sh previously reported OK on 11 files when run standalone; fixed in 466b626b (manifest and listing next to the image, no fallback).
4. W11's proc code needs L07's cred and fd-table symbols to link on the host; W11 must merge W10 first.

## Merge-readiness list (userspace)
Ready to merge, HOST-TESTED: W02-merge bc3309c then W03-merge2 21a66ad; W01-merge6 1a75c1f4 (carries merge2..5); W05-merge 44a4e13; W06-merge 466b626b; W04-merge ea1f2821.
Not ready: any claim that userspace runs on Axiovarn (no QEMU result for dash, toybox, init or the rootfs).

## Review 6 (2026-11-28): userspace hygiene and signals-related facts
- Userspace is still NOT QEMU-TESTED: no run of dash, toybox, init or the rootfs on Axiovarn exists. Everything above remains HOST-TESTED only.
- Hygiene branches I verified since review 4 (all scripts only delete directories they created with mktemp, caller-owned dirs survive, sentinel tests): W05-hygiene e42bcc75 (dash sha 4f26be5c..., 16/0), W06-hygiene d5aeb0da (toybox sha 6048d62d...), W03-hygiene 85da3f2c + hygiene2 38893003 (libc.a sha 7eac7bd5... unchanged), W07-hygiene dc66ded4, W09/W10/W12 hygiene branches. musl/build.sh and fetch.sh use an `.axv-owner` marker; a hand-copied marker is accepted by design.
- Repo hygiene lint (W08, 75cba033) and runner hardening (runnerhard2 2301e4fc) are described in docs/SCHED-STATUS.md, review 6.
- W11 proc/signals: host-only, sig1d proc 188 / proc_sig 148 / proc_sched_real 27, flag-off kernel identical to main, flag-on build still stops at axfs/perm.h.
