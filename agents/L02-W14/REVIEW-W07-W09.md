# Review of W07 (tests/make) and W09 (scripts/check-tools.sh), T002

Reviewer: L02-W14. Date: 2026-11-28. Status: W09 REVIEWED (below). W07 still PENDING, no tests/ committed yet.

## Evidence
- Branches agent/L02-W07 and agent/L02-W09 are each 3 commits ahead of main; all 3 are STATE/HANDOFF/merge commits.
- No tests/ directory in L02-W07's worktree. No scripts/check-tools.sh in L02-W09's worktree (scripts/ holds only the launcher scripts from main).
- Both STATE.md files say IDLE, no task assigned.
- No top-level Makefile exists on any L02 branch either (W01 is also idle, 3 commits ahead), so even a W07 test suite would have nothing to run against.
- I mutated nothing and verified nothing. No claim about correctness of either deliverable is made here.

## W09: scripts/check-tools.sh (agent/L02-W09 @ 7033c15), reviewed 2026-11-28

Method: ran the script for real on Mother (read only, no mutation of W09's files). Scratch dir: session scratchpad. Host has every tool, so "missing" cases were produced by env overrides and by a PATH made only of symlinks.

### Verified working
- Baseline, all tools present: every line ok, `doctor: all required tools present`, rc=0. Versions real (clang 23.1.3, QEMU 11.1.2, Limine 12.9.4).
- Each of CC, LD, MAKE, XORRISO, QEMU, PYTHON3, LIMINE pointed at a nonexistent program: names exactly that tool, hint printed, rc=1 (7/7).
- Same 7 hidden by removing from a restricted PATH (the real mechanism): 7/7 rc=1, correct tool named.
- Two missing at once: both listed, count 2, rc=1.
- Optional git and qemu-img missing: "optional" lines, rc=0.
- Non-executable file named clang on PATH: reported MISSING (correct).
- OVMF_CODE=/nope: MISSING rc=1. LIMINE_DIR nonexistent / empty / partial: MISSING, lists exactly the absent files, rc=1.
- Flags: -h rc=0, -x rc=2 with usage on stderr, -q prints only problems plus summary.
- Read only: strace of the script shows no write-mode open, unlink, rename or mkdir by the script itself (the only O_RDWR attempt and eventfd writes come from `qemu-system-x86_64 --version`). Runs fine from an unwritable cwd and with `env -i`, stdin from /dev/null.
- Portability: bash-as-sh and busybox ash both pass. `sh -n` clean, shellcheck clean.
- Integration: W01's Makefile `doctor` target passes CC/LD/MAKE and already maps make's default CC=cc / LD=ld to clang / ld.lld, so the default `make doctor` checks the right programs.

### Findings (none blocks T002; ordered by importance)
1. FALSE PASS, OVMF_CODE accepts a directory: `OVMF_CODE=/tmp` -> "all required tools present", rc=0. `[ -r ]` is true for directories. Same for an empty (0-byte) file. Fix: `[ -f "$OVMF_CODE" ] && [ -s "$OVMF_CODE" ]`. Same `-f`/`-s` test for the autodetected paths and for the four Limine files (0-byte limine files were accepted, rc=0).
2. FALSE MISSING, CC/LD with arguments: `CC="clang --target=x86_64-elf"` or `CC="ccache clang"` -> MISSING (looks up the whole string), rc=1. Users do set CC this way. Fix: check only the first word (`set -- $CC; prog=$1`), or document that CC must be a bare program name. Low risk today because the contract defaults are bare names.
3. NO TIMEOUT on `--version`: a tool whose --version hangs makes the script hang forever (verified, killed by timeout 8 with rc 124). Fix: wrap with `timeout 5` when available.
4. ONLY PRESENCE IS CHECKED: a tool that exits 1 with no output (`XORRISO=./bad`) is shown `ok`. Acceptable for "is it installed", but then the line should not imply a working tool. Optional: warn when --version exits non-zero.
5. Minor: `OVMF_CODE=` (empty string) silently falls back to autodetect, which is reasonable but undocumented. Extra positional arguments are ignored (rc=0). OVMF VARS file is not checked; QEMU run scripts may need it (ask L06). No check that limine's version matches the BOOTX64.EFI files.

### W09 verdict
Mostly honest and works: it fails loudly and correctly for missing tools in every case I could produce, and does not hardcode success. Findings 1 to 3 are cheap fixes; please have W09 fix 1 (a real false-pass) before T002 is called done.

### W09 re-review (agent/L02-W09 @ c13f651), 2026-11-28
Fixed and verified: findings 1 (OVMF/limine accept only non-empty regular files), 2 (CC/LD/MAKE with arguments: first word used), 3 (timeout on --version, hung required tool is MISSING, hung optional is a note), 4 (found but --version fails: `ok ... (found, version query failed, exit N)`, rc 0, per L02). Finding 5 (OVMF VARS) skipped, accepted.
Added by W09 beyond my findings: GNU Make >= 4.3 check (justified, W01's Makefile uses grouped targets `&:`).
Evidence: tests/doctor/test-check-tools.sh runs 24/24 pass, rc 0. I mutated a COPY of the script (their files untouched), 13 mutations, every one turned the suite red with the expected cases failing: drop `-f`, drop `-s`, OVMF back to `-r`, limine back to `-r`, no first-word split, no timeout, hung handling off, make version gate weakened (4.x), make version note_missing removed, exit 1 -> 0, missing counter disabled, optional counted as required, finding-4 branch removed. No mutation survived, no mutation failed to apply.
Remaining small gaps (not blockers): (a) `-q` hides the "version query failed" note, since it goes through say(); fine but not tested. (b) Version parse needs the English "GNU Make N.M" banner; a localized make would be flagged MISSING. Tested with LC_ALL=de_DE.UTF-8 here: no false failure on this host, but only because no German catalog is installed, so unverified. (c) Test baseline case depends on the host having the full toolchain.
Verdict W09: approved from my side.

## W07: tests/make (agent/L02 @ c5752c1, 12 test files), reviewed 2026-11-28

Method: froze c5752c1 into a private copy (git archive), mutated COPIES of Makefile and make/targets.mk (never W07's files), ran the whole suite on each mutant inside `bwrap` with a read-only root, so nothing real could be deleted even if a guard mutation removed protection. Control (harmless mutation) = suite green. 46 single mutations + 7 double mutations (53 runs). Harness and results are local (~/.cache/axiovarn/L02-W14), nothing in /tmp.
Baseline: `make check-make` green, 12 files (clean_guard 88, clean_paths 18, clean 30, delegate_paths 11, delegates 43, dry_run 16, exit_codes 79, guards 31, missing_delegate 21, parallel 8, userspace_iso 35, version 11).

### Safety of the shim-rm approach: no test can delete anything real
- Dynamic check: ran the full suite under `strace -f -e unlink,unlinkat,rmdir,rename*,truncate`. 2925 syscalls. Every ABSOLUTE path touched is inside the suite's own temp dirs (plus make's own jobserver fifo in the earlier /tmp run). Zero hits on /usr, $HOME or any path outside the sandboxes. The 102 relative deletes are `build`, `out`, `.config` run with cwd = the sandbox.
- Static: every dangerous value (BUILD="" "/" "." ".." "/usr" "$HOME" ".git"..., CONFIG likewise) is used either with `make -n` (test_clean_guard) or with the shim `rm` first on PATH that only logs (test_clean). The only real deletions are of directories created by mktemp inside the suite's scratch dir.
- Weakness (not a current risk): the shim only intercepts a command literally named `rm`. If someone changes the recipe to `/bin/rm`, `$(RM)` with an absolute path, `find -delete` or `rmdir`, test_clean.sh's dangerous-value loop would run for real. test_clean_guard.sh stays safe because it is all `-n`. Suggestion: also run test_clean.sh's loop under `-n` or in a private mount namespace, and add a case asserting the recipe still contains a bare `rm`.
- Verified side effect of the new rule: sandboxes now live under ~/.cache/axiovarn/L02-W07 (TMPDIR honoured). W07 also fixed the sandbox leak I noticed (second new_sandbox leaked the first).

### Mutations that were KILLED (suite went red with the expected test): 45 of 53
exit-code passthrough (to 0; only exit 1 swallowed), missing-delegate rc=0, missing-file branch off, non-executable branch off, 33 mapped on test, 33 mapped on iso, 33 unmapped on run, 1 mapped as pass, 124 mapped as pass, --headless dropped on run / debug, run/debug/test not depending on iso, iso not depending on kernel, ISO inputs (mkiso.sh, Limine files) not triggering rebuild, --debug dropped, --iso dropped, `-n` running a delegate (+ prefix), clean also removing .config / using fixed `build` ignoring BUILD, distclean keeping .config / not cleaning build / removing a source file, default goal changed, only-goal guard, BUILD-empty guard, `.git`/`.worktrees` guard, git-tracked guard, outside-tree marker guard, symlink (realpath) guard, CONFIG outside tree / directory / tracked guards, GNU make 4.2 and 3.x version guards, and all six delegate env vars (AXV_ISO, AXV_BUILD, AXV_CONFIG, ISO, KERNEL, BUILD) plus the absolute-path helper (killed by the chdir test in test_delegate_paths.sh, which checks all six are absolute and resolvable).
Note the env vars are set twice (top-level `export` and the inline AX_DELEGATE_ENV). Removing only one copy is an equivalent mutant, I removed both.

### W01's guard bug (default BUILD refused in a path containing .worktrees)
CAUGHT now. I re-introduced it (absolute instead of source-relative path in ax_b_rel) and test_clean_paths.sh went red ("default make clean works inside a /.worktrees/ path", "build/ still exists"). Before that fix every sandbox lived under a plain temp dir, so the suite could not see it (confirmed by hand: same mutation in a `.worktrees/x` dir gives "refusing to clean BUILD='build': it is or contains .git or .worktrees"). W07 now builds a sandbox under a path containing /.worktrees/ and /.git-like/.

### Mutations that SURVIVED (8), with my assessment
1. `modules` stub text changed to "built ok": no test touches `make modules` at all. Real gap, but it is a stub target. Add: rc 0 and output says STUB / "nothing was built".
2. `CFLAGS = -O0` (replaces instead of appends, ignores environment CFLAGS): no test for the contract "CFLAGS appended, not replaced". Real gap against T002-PLAN.md.
3. Quote/space guard for BUILD removed: no test passes a BUILD with a space or quote. Low risk (recipes use ax_sq quoting) but the refusal is untested.
4. Same guard for CONFIG removed: same gap.
5. CONFIG-empty guard removed: equivalent mutant, the "not inside the source tree" check still refuses (abspath of "" is the source root). Not a gap.
6. `$(wildcard boot/limine.conf)` dropped from the ISO rule in targets.mk: equivalent mutant, AX_ISO_INPUTS in the top Makefile also lists LIMINE_CONF. Not a gap.
7. MAKE_VERSION-empty guard removed: practically unreachable (needs `make MAKE_VERSION=`). And `.DELETE_ON_ERROR` removed: no test checks that a failed recipe deletes its half-written target. Minor gaps.

### Other observations
- Weak assertion: "ISO override reaches mkiso env" matches `ISO=<path> ` as a substring of `AXV_ISO=<path> `, so the plain ISO variable's value is not checked on its own (its absoluteness is checked in test_delegate_paths.sh, which is why no mutation survived). Anchor the match with a leading space.
- Real-tree note: while I was working, L02's HEAD moved from a state where test_delegates.sh was stale (11 failures after the absolute-path/--headless change in targets.mk) to c5752c1 where W07 updated it. Please always check `make check-make` after a merge into agent/L02.
- The suite runs only against stubs; nothing here proves the real mkiso.sh, run-qemu.sh or axv-test work (W15's integration job).

### W07 verdict
Approved from my side. Strong coverage: 45 of 53 mutation runs killed, 2 of the 8 survivors are equivalent mutants, the destructive paths are safe, and W01's guard bug is now caught. Ask W07 to add tests for survivors 1 to 4 (modules stub, CFLAGS append, quote/space guards).
