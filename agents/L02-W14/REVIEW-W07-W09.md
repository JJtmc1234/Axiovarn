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

## W07: tests/make
PENDING. Not committed when this was written. Plan for the review once it lands (mutate a COPY of the Makefile, never their files):
1. `test` target swallows the delegate's exit code (append `|| true`) -> suite must go red.
2. Missing delegate script gives silent success instead of "not yet available (owner Lxx)" -> must go red.
3. `clean` removes more than build/ (e.g. .config) -> red; `distclean` must not remove source files.
4. `iso`/`run` skip env passthrough (AXV_ISO, AXV_BUILD, AXV_CONFIG) -> red.
5. Break an ordering dependency and run `make -j8` repeatedly (not once) -> red.
6. Ignore overrides (BUILD=, CC=) or replace instead of append CFLAGS -> red.
Also: stubs only (no real QEMU, no disk writes), non-zero exit when any case fails, stub exits 1/2 propagate unchanged, `make check-make` exists.
