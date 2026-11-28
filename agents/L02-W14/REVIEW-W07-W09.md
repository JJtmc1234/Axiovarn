# Review of W07 (tests/make) and W09 (scripts/check-tools.sh), T002

Reviewer: L02-W14. Date: 2026-11-28. Status: BLOCKED, nothing to review yet.

## Evidence
- Branches agent/L02-W07 and agent/L02-W09 are each 3 commits ahead of main; all 3 are STATE/HANDOFF/merge commits.
- No tests/ directory in L02-W07's worktree. No scripts/check-tools.sh in L02-W09's worktree (scripts/ holds only the launcher scripts from main).
- Both STATE.md files say IDLE, no task assigned.
- No top-level Makefile exists on any L02 branch either (W01 is also idle, 3 commits ahead), so even a W07 test suite would have nothing to run against.
- I mutated nothing and verified nothing. No claim about correctness of either deliverable is made here.

## Plan for the real review (once code lands)
W07 (tests/make, `make check-make`): for each test, apply a mutation to a COPY of the Makefile (never their files) and require the suite to go red:
1. `test` target swallows the delegate's exit code (append `|| true`) -> must fail.
2. Missing delegate script produces silent success instead of "not yet available (owner Lxx)" -> must fail.
3. `clean` removes more than build/ (e.g. also .config) -> must fail; `distclean` must not remove source files.
4. `iso`/`run` skip env passthrough (AXV_ISO, AXV_BUILD, AXV_CONFIG) -> must fail.
5. Parallel `make -j8` race: break an ordering dependency -> must fail (run repeatedly, not once).
6. Variable overrides (BUILD=, CC=, CFLAGS appended not replaced) ignored -> must fail.
Also check: tests use stubs only (no real QEMU, no disk writes), exit non-zero when any case fails, and a stub that exits 1/2 propagates unchanged.

W09 (check-tools.sh, `make doctor`): run with PATH restricted to hide each of clang, ld.lld, make, xorriso, qemu-system-x86_64, OVMF, limine in turn; each must be named in output and exit non-zero; with all present exit 0. Verify it is read-only (strace or inspect for writes), does not hardcode "OK", and finds OVMF via real path probing.

## Verdict
Cannot approve or reject. Re-request review when W07 and W09 commit real files.
