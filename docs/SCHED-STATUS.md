<!-- SPDX-License-Identifier: MIT -->
# Scheduler, syscall and exec (T008) status

Maintained by L05-W15 (QA). Levels: HOST-TESTED, QEMU-TESTED, NOT TESTED. Only claims I reproduced myself are marked tested.
Review 5 added 2026-11-28 (section 'Review 5'). Review 4: 2026-11-28 (sections 'Final-tip verification' and 'Open findings, review 4' are new; the integ sections below are the older review 3 and are kept for history). Integration branch: `agent/L05-integ` (scratch worktree, local, not pushed to main).

## Final-tip verification (review 4, main 7467771; fresh worktree on each exact commit)
| Branch tip | Level | Result |
|---|---|---|
| W08-merge 591d772 | HOST + QEMU | host 22/0, guard 4, sched.sh pass=20 rc 33, negatives rc 35 |
| W08-fpu 9565364 (2 commits on main) | HOST + QEMU (selftest only) | host `sched pass=25 fail=0`; with the test-only no-FPU-save knob `FAIL sched.fpu-xmm-per-thread` (24/1); guard 5 PASS; freestanding -Werror ok; build 0 warnings; `tests/qemu/sched.sh` pass=23 fail=0 rc 33; `--negative=nofpu` rc 35, `--negative=pending` rc 35, `--negative=suspended` rc 35. SCAFFOLDING: sched_selftest.c sets CR0.EM=0/MP=1 and CR4.OSFXSR|OSXMMEXCPT itself; sched_arch.c only does fxsave/fxrstor and relies on L04's CPU init |
| W09-merge 67fa0a4 (comment-only on 1aa8c84) | HOST | `cc -E -P` of preempt.h before and after: identical sha256; run-preempt.sh 32/0; run-host.sh 22/0; build 0 warnings. QEMU preempt on 1aa8c84 in a scratch merge with agent/L04-combo e503905: pass=16 rc 33, nohook rc 35 (not rerun for 67fa0a4) |
| W10-merge 30169bb | HOST + QEMU | diff over f5c8883 = the AX_O_DIRECT `#ifndef` guard only; builds with W01 merge2 and merge3 overlays: 0 warnings (f5c8883 + merge3: 5 `macro redefined` warnings, the negative); host 148/0; ring3 rc 33 with W12_REF=7b7dd89 L04_REF=main |
| W10-merge-rev8 7014532b | HOST + QEMU | host `syscall pass=178 fail=0`; build 0 warnings; ring3 rc 33; `--negative-dispatch` rc 35. gcc -O2 -Wmaybe-uninitialized on handlers.c: 14fefa2 warns (`kbuf`), 7014532b 0 warnings |
| W11 (b142e5b merge, 2a139a8 current) | HOST | proc 154/0, proc_sched 22/0, proc_path 34/0 earlier; does not link standalone (needs L07 cred/fd-table symbols and W10 merged first) |
| W12-merge 7b7dd89 | QEMU | usermode rc 33, `--negative` rc 35, `--negative-fork` rc 35 (overlay: syscall_dispatch.h from W10-merge d7d5c25) |
| W13-merge 84e5c0e9 | HOST + QEMU (scratch overlay) | host 94 / 234 (AX_REAL_ELF_DIR W06 or W07 musl dirs) / 154 (three ELF args), fail=0; default build 0 warnings. QEMU reproduced on scratch merge of agent/L04-queue1 3a9f175 + 84e5c0e9 with overlays W12 agent/L05-W12-clean 7245a20d, W10 7014532b, W01 merge6 1a75c1f4, hello = W06 tests-musl/hello and the kmain patch inside run.sh: rc 33, `mm_nx pass=9`, `hello, axiovarn`, `END exec_qemu pass=19 fail=0`; negative (ax_cpu_fpu_init wrapped to 0): `EXCEPTION #UD` at ring 3 RIP 0x4016d8, no hello PASS, rc 124. Default (flags off) boot kernel lines identical to L04-W15 keep/queue1/default-uefi.txt. Not a pushed ref, so QEMU-TESTED only on this overlay |
| W14-merge f9ea1538 | HOST | `make -C tests/t008/host check` with ROOT_SCHED=591d772 ROOT_SYSCALL=7014532b ROOT_PROC=2a139a8 ROOT_EXEC=c0c6b1b: sched 28, syscall 29, elf_adv 111, dispatch_adv 57, procinfo_adv 44, procinfo_adv_plain 44, all fail=0. The weak fakes in stub_fs.c do not change results, so procinfo does not exercise credentials or fd flags |

## Review 5 (2026-11-28, scratch merges into main e330ce7a..7652f3c7; my own runs, KVM)
| Branch tip | Level | Result |
|---|---|---|
| W12-inttest through b57f7de0 (STAR 0x13 + ring-3 interrupt test) | HOST + QEMU | old STAR (`--negative-oldstar`): #GP err 0x18 in 12/12 runs (6 UEFI, 6 BIOS), SS read by ring 3 = 0x18 after SYSRET, 0x1b after iretq; default rc 33 15/15 UEFI and 15/15 BIOS; host usermode suite pass; usermode.sh, sched-user 8/0, preempt 16/0, syscall-ring3 rc 33. W13 exec test with and without the fix: 0 #GP in 20/20 UEFI + 20/20 BIOS each, so the exec symptom was NOT reproduced; the deterministic reproduction is `--negative-oldstar`. Intel behaviour is from memory of the SDM only; only the AMD/KVM measurement is verified |
| W12-inttest 75cdbff1 (`cli` on the syscall exit path) | QEMU | default 10/10 rc 33 (db_bad=586, db_bad_if=0); `--negative-nocli` 4/4 rc 35 (db_bad_if=586). Deleting only the `cli` inside ax_enter_user or inside ax_enter_user_frame still passed (not tested by that commit; follow-up 4d86170b not verified by me) |
| W13-clean 5f3d0b22 | HOST + QEMU | host 112 / 252 (W06 musl) / 172, 0 warnings; QEMU UEFI and BIOS rc 33, exec_qemu pass=23, seeded; unseeded rc 33 with exactly one WARN; FPU-off + AX_BOOT_TEST rc 35 (#UD at ring 3). Rejection tests: -DAX_EXEC_TEST_ZERO_RANDOM and my own memset mutation both give rc 35 (18/2). The predecessor 48f5e8ff did NOT fail QEMU on zeroed AT_RANDOM. Unseeded boots give identical AT_RANDOM bytes on every boot (predictable); reader suite is host-only |
| W08-kstackname 235e39fb | HOST + QEMU | AX_KSTACK_SIZE clash with paging.h reproduced (freestanding TU with paging.h + random.h or sched.h); fixed; default kernel .text/.rodata/.data hashes equal main's; sched 42/0 host, 31/0 QEMU, sched-user 8/0 |
| W09 bind4 5d202bf9 (stack: intr2 + bind + rounding + guard) | HOST + QEMU | run-all 17/17; preempt 109, waitq_real 32, wait_bind 34 on cc/gcc/clang; QEMU preempt 37 pass 0 fail 1 SKIP rc 33 (SKIP = ring-3 user-return hook, host only), noproducer rc 35, nohook rc 35; build matrix with CFLAGS variants rc 0. 6 of my 7 mutations fail by name; one (INTR flag ignored) still ends by timeout. merge-tree against e330ce7a conflicts in waitq.c (SPDX line), resolved by taking the tip |
| W13 earlier (main1 48f5e8ff) | superseded | see W13-clean |

## W11 / kernel/proc: HOST-ONLY, NOT MERGEABLE yet
State (my results, 2026-11-28): host unit tests only (ASan+UBSan, fakes). With W10's syscall_dispatch.h overlaid: proc 154/0, proc_sched 22/0, proc_path 34/0 on W11-merge b142e5b (stale; W11's working tip is 2a139a8, not a merge branch). It does not compile or link into the kernel: `ax/syscall_dispatch.h` (W10) and `axfs/perm.h` (L07) are missing on main, and the process layer needs L07's cred and fd-table symbols (ax_cred_init_root, ax_cred_has_cap, ax_fdtable_set_owner, ax_fd_get_cloexec/flags, ax_fd_set_flags) plus T005's ax_kzalloc/ax_kfree-or-ax_alloc contract. No QEMU run exists. Do NOT merge b142e5b. L05 will have W11 build a fresh merge branch on main once the dispatcher round is in; I verify that one, not b142e5b.
proc: HOST-TESTED with overlay (proc 154, proc_sched 22, proc_path 34 on b142e5b + W10 30169bb; W11 2a139a8 reports 181+22+34), not linkable into the kernel on main.
Archie merges NO W11 branch now. Before a W11 merge: W10 (30169bb, rev8 7014532b) in main; L07's staged merge (axfs/perm.h and fs/sys backends); W12's ax_user_regs round; then W11 builds agent/L05-W11-merge2 on that main and it is verified as one unit (the kernel build must link, not only host targets). Earlier order:
 1. W01-merge6 (ABI headers) -> 2. W10-merge-rev8 7014532b (syscall_dispatch.h, handlers) -> 3. W12 usermode (ring 3 entry) -> 4. L07 perm/cred and fd-table (axfs/perm.h, fdtable) -> 5. T005 allocator contract (unassigned) -> 6. W11 fresh merge branch -> 7. W13 exec (also needs T005 paging/mm and L04 arch_init).

## Open findings, review 4
1. Author emails: see USERSPACE-STATUS.md. Do not set identity in the shared .git/config; use GIT_AUTHOR_*/GIT_COMMITTER_* env vars.
2. W08-fpu depends on L04's ax_cpu_fpu_init: on a real boot FXSAVE faults until it lands (selftest scaffolding hides that).
3. W13's QEMU result needs L04's queue1 mm and arch_init plus four overlay branches; it is not reproducible from main yet.
4. W13's old tip labelled a glibc binary as musl; fixed in 14501cd and later, and run.sh now refuses glibc ELFs (exit 65).

## OLDER (review 3) integration build: agent/L05-integ c296f09 (local branch, local scratch worktree)
Base main 571ce09. Merged with NO textual conflicts: agent/L04-W01 2562c61, agent/L04-int 647758f (L04 combined; arch_init did NOT run), agent/L05-W12-clean 850facc, agent/L05-W08 d182c2f, agent/L05-W09 e9b35c7, agent/L05-W10 c4c4520, agent/L05-W11 9fbfec1 (W11 head is now af1c809, not re-merged), agent/L05-W13 271f5c7.
Merging L04-W06's draft alloc.h/paging.h was tried and aborted: it conflicts with main's `ax/alloc.h` (ax_alloc/ax_free), so W11 still cannot compile.

Local glue, NOT for main: `kernel/integ/Makefile.inc` (excludes: host tests under kernel/**/tests, L04 arch_init.c, all of kernel/proc and kernel/exec), `kernel/integ/kalloc_stub.c` (1 MiB bump arena for ax_alloc/ax_free, plus `ax_mmio_map` returning NULL, standing in for T005), `kernel/integ/isr_wrap.c` (pulls L04's isr.S into the build through `.include`, because kernel/Makefile.inc only compiles *.c). Each test script enables its own selftest with `CFLAGS=-D... LDFLAGS=--wrap=kmain`, so no kmain edit is needed.

## QEMU-REPRODUCED (rc=33 = pass; raw serial logs were produced on the local branch agent/L05-W15, not on main; the key lines are quoted in the table)
| Item | Command (in the integ tree) | Result |
|---|---|---|
| W08 scheduler, cooperative | `sh tests/qemu/sched.sh` | `AXV-TEST END sched pass=15 fail=0 skip=0`, rc 33 |
| W12 ring 3, SYSCALL/SYSRET, fixup copy, set_fs_base | `sh tests/qemu/usermode.sh` | 11 copy/fs-base PASS + `PASS usermode.ring3_syscall_roundtrip (exit=0 cs_ring3=1)`, rc 33 |
| W12 negative control | `sh tests/qemu/usermode.sh --negative` | `FAIL usermode.unhandled_pf`, rc 35, "NEGATIVE CONTROL OK" |
| W10 dispatcher via ring 3 | `bash tests/qemu/syscall-ring3/run.sh OUTDIR` | `PASS syscall.ring3_dispatch`, `END syscall-ring3 pass=1 fail=0`, rc 33 |
| W10 negative control | same with stub_getpid returning 2 (reverted after) | `FAIL syscall.ring3_dispatch`, rc 35 |

Caveats on what these prove:
- W10's run.sh does NOT build the integ tree. It assembles its own kernel from pinned refs (W12 87c6a18558, L04 565b8c77ae) plus the working-tree kernel/syscall/*.c. It proves W10's dispatcher on that base, not on the merged integ kernel. W08 and W12 scripts do build the integ tree.
- Each selftest is a separate boot. No single image runs sched, ring 3 and the dispatcher together yet.
- Ring 3 code is a hand-assembled snippet in the kernel image on a private test page table, not an ELF loaded by the exec path.
- The earlier symbol-override problem (real dispatcher overrides W12's hook, silent rc 0) was reproduced by me on W12 53db8a3 + W10 6b6cd0b; L05 reports it fixed in W12 909c365. I did not re-run the combined case, since W10's test installs no hook.

## HOST-TESTED
| Item | Result |
|---|---|
| W08 sched host test | `sh tests/host/sched/run-host.sh`: pass=17 fail=0 |
| W10 syscall host test | 28 pass (earlier head 654af6b), not re-run on c4c4520 |
| W11 proc | 56 pass at 8286869; not re-run on af1c809 |

## DOES NOT LINK / NOT RUN
| Item | Why |
|---|---|
| W11 process model (kernel/proc incl. new proc_exec.c) | `ax_kzalloc`/`ax_kfree` do not exist; main's alloc.h has `ax_alloc`/`ax_free`. T005 contract unresolved |
| W13 ELF loader and exec (kernel/exec incl. exec_op.c) | Needs `ax_map_alloc`, `ax_aspace_copy_to`, i.e. T005 paging. Host tests only, not re-run |
| W09 preemption, waitq | Compiled and linked into the integ kernel (L04-int supplies ax_ticks), but no QEMU selftest of preemption exists, so NOT TESTED. Its tests under kernel/sched/tests/ define main and must live outside kernel/ |
| L04 arch_init (IDT/APIC/timer boot path) | Not run (known not to boot clean) |
| W14 | No deliverable reviewed |

## Findings still open (for L05/L06/L02)
1. kernel/Makefile.inc compiles only *.c: L04's isr.S is never assembled (worked around with isr_wrap.c).
2. kernel/**/*.c glob swallows host tests that define main().
3. alloc contract: proc.c wants ax_kzalloc/ax_kfree, main has ax_alloc/ax_free.
4. ax_mmio_map (T005) and ax/boot.h used by arch_init are not on L04-int/main.
5. A weak-symbol hook design lets a linked dispatcher override a test hook silently (fixed by W12 909c365 per L05).

## Review 6 (2026-11-28; written against main 7cacb930): what I reproduced since review 5
All results are mine, from a fresh `git worktree add --detach` on main plus a scratch merge of the tip (scratch author env vars), `ulimit -c 0`, coredumpctl count 235 before and after. QEMU runs use KVM.
- **W12 sanitise2 8e221cd5 (merged):** SYSRET path ANDs rflags with 0xDD5 and ORs 0x202; non-canonical rip is replaced by 0x00007FFFFFFFFFFF so the process faults in ring 3 (measured: IRETQ faults in RING 0 on this AMD/KVM host without the substitution). usermode-int default rc 33, `noncanonical rip: ring-3 fault vec=14 ... kernel_gp=0`. `--negative-nocanon` is weak on AMD (SYSRET faults in ring 3): it proves only that the guard is present. Intel/AMD SYSRET behaviour is from memory, manuals not read.
- **W10 usercheck / sigslots3 (merged):** dispatcher final guard maps restart codes to -EINTR (TEMPORARY, until a user-return path exists), ENOIOCTLCMD to -ENOTTY for ioctl else -EINVAL; setpgid/getpgid/getpgrp/setsid/getsid/kill/tkill/tgkill/rt_sigsuspend/rt_sigaction/rt_sigprocmask handlers return ENOSYS while the ops slot is NULL (no backend fills them on main).
- **W10 ucfu4 6e51d7a5 (now merged in main, ac6c9663):** host syscall 438/0, boot 24/0, run-all 25/0; QEMU syscall-ring3 default rc 33, `--negative-fixup` rc 35 by name `syscall.ring3_kernel_pf_without_fixup`; mmap hint policy (non-FIXED unusable hint ignored; FIXED unaligned EINVAL, below 0x10000 EPERM, kernel half / past top ENOMEM: the ENOMEM-at-top is OUR decision, the rest was probed on host Linux by W10). My mutants A, G, H, J, K killed by name; F (`p < MAX` to `p <= MAX`) survives and is equivalent (len 0 returns early; at p == MAX `len <= 0` is false).
- **W11 round 3 (main1d 465bbacd, sig1d f4aaff44, ifaceclean2 2b7f323e, host/build only): verified on main c9953414, NOT yet on main.** flag-off kernel sections identical to main (0 warnings); proc 188/0, proc_sched 22 or 38, proc_path 34, proc_sig 148, proc_sched_real 27 (not ASan); kernel-half-only predicate mutant caught by named cases. The earlier 185/1 was a stale test pointer (0x5000 below AX_USER_RANGE_MIN), fixed. `make AX_PROC_ENABLE=1` still stops at axfs/perm.h (the process layer is not linkable). SIGNALS-INTERFACE.md sections 1-4 and 9 re-checked by git grep against main; sections 5-8 NOT checked.
- **Hygiene state:** runnerhard d0ec36e6 and runnerhard2 2301e4fc (both merged; qemu_runners 27 PASS, mutate.sh 21/21 CAUGHT, hygiene gate treats a missing suite or rc 77 as FAIL; the fake-tree self-test was not run by me). Lint agent/L05-W08-lint 75cba033 (PASS, NOT yet on main): `0 failing, 66 warnings`, hygiene_lint 132 PASS, outer-index isolation verified (the old mini repo staged files in the OUTER index when AX_TMP was inside a worktree; fixed). Class-B misses remain by design: concatenated paths, `L0${N}-W01`, `P=${P}varn`, os.path.join with separate components, run-time built ids.

## NOT TESTED (honest list, review 6)
- Any signal DELIVERY: signal frame, rt_sigreturn, restart rewind, ring-3 handlers (needs W12 ax_user_regs). Nothing from kernel/proc runs in QEMU.
- Heavy-load behaviour of preempt-user (a busy-loop test hung past 400 s and was stopped; only `taskset -c 0` gave rc 33).
- Intel hardware behaviour of SYSRET/IRETQ (this machine is AMD).
- Hygiene lint on real-script SAFE sentinel runs and W08 merge-order variants 10/11/12.
- run-all on current main 7cacb930: `host tests: 26 passed, 0 failed, 0 skipped` (38 s).
- QEMU negatives (`--negative`, `-dispatch`, `-random`, `-kill`) in syscall-ring3 share one generic FAIL name (`syscall.ring3_dispatch`); only `--negative-fixup` has its own name.
- W11 SIGNALS-INTERFACE.md sections 5-8 and the per-signal tables are NOT fact-checked by me.
- Flag-on proc link (`make AX_PROC_ENABLE=1`) still fails at axfs/perm.h.
