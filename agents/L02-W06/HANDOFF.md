# L02-W06 HANDOFF

File: make/targets.mk (include from top Makefile; all vars use ?=). Tested only with stub scripts; not with real L06/L08 scripts or W01's Makefile.
- $(ISO): $(KERNEL) runs scripts/mkiso.sh (owner L06). `iso` is a phony alias of $(ISO). run, debug, test depend on iso.
  $(KERNEL) comes from L06's kernel/Makefile.inc; with no rule, make stops "No rule to make target 'build/kernel.elf'" (W01 may provide a clearer stub).
- run -> scripts/run-qemu.sh --iso $(ISO); debug -> same + --debug (owner L06); test -> tests/boot/axv-test (owner L08).
- Env to delegates: ISO KERNEL BUILD AXV_ISO AXV_BUILD AXV_CONFIG.
- Missing/non-executable delegate: stderr "make <t>: not yet available: <path> does not exist|is not executable (owner Lxx)", status 69 from the recipe, make exits 2.
- EXIT CODES (L02 decision): GNU make cannot return a delegate's code. Any delegate failure => make exits non-zero (2) and prints on stderr
  "make <t>: <script> exited with status N" (format is stable, may be parsed). Exact codes need running the script directly:
  tests/boot/axv-test, tests/boot/smoke.sh, scripts/run-qemu.sh.
- run/debug ONLY: status 33 (guest pass via isa-debug-exit, documented in scripts/run-qemu.sh header; not yet confirmed by L06-W04 running it)
  is success: prints "guest reported pass (isa-debug-exit 33)", make exits 0. Any other non-zero fails. test never maps 33.
- modules: approved STUB, says nothing was built, exit 0.
- clean: rm -rf $(BUILD). distclean: clean + rm -f $(CONFIG). The BUILD safety guard lives in the top Makefile (W01, bbf3b56); targets.mk adds no second guard.
  Gaps in that guard (W07's tests/make/test_clean.sh, 8 FAIL on agent/L02 merge 76f13a3): BUILD=/usr not refused; distclean with CONFIG=/ , '' , '.' not refused. Owner: W01.
- Quoting: all paths and env values go through ax_sq (single-quote safe, tested paths with ' in tests by W07 pass); messages use printf, not echo.
- ISO also depends on $(wildcard boot/limine.conf) (mkiso.sh dependency is in the top Makefile).
- make's own "Error N" line is NOT the delegate's code; the real code is on the "exited with status N" line.
- 33 mapping for run/debug: confirmed on a scratch kernel (L06-W04, real KVM boot: outl(0xf4,0x10) -> 33, outl(0xf4,0x00) -> 1); the real kernel has no debug-exit helper yet (ax_debug_exit coming). Status 1 is a failure everywhere. W07 tests/make/test_exit_codes.sh already covers run/debug failing on status 1.

## Update (abs paths, headless)
- Delegates now get ABSOLUTE ISO, KERNEL, BUILD, AXV_ISO, AXV_BUILD, AXV_CONFIG (realpath -m at run time); run/debug get an absolute --iso. Reason: axv-test chdirs into tests/boot/cases (W15 integration bug). Spaces in BUILD/ISO are unsupported (make splits prerequisites).
- run and debug ALWAYS pass --headless (agents never open GUI windows; no switch to turn it off in our targets, humans run scripts/run-qemu.sh directly). Need L06-W04's run-qemu.sh to keep accepting --headless.
- Headless run without a guest debug-exit ends with run-qemu.sh's timeout, status 124: a FAILURE, never mapped to success. 33 is still success for run/debug only.
- `make help` text lives in the top Makefile (W01): needs "run/debug are always headless; end with 124 (failure) unless the guest writes debug-exit 0x10 (status 33 = pass)".
- New test: tests/make/test_delegate_paths.sh (11 checks: chdir delegate, BUILD=out, --headless, abs --iso, 124 fails). W07's test_delegates.sh still expects the old relative env values (9 FAIL); W07 to update.
- Scratch/test output: tests run with TMPDIR=~/.cache/axiovarn/L02-W06 (not /tmp).

## Update (make test builds its own ISO)
- `make test` no longer depends on `iso`. It (1) fails fast if tests/boot/axv-test is missing/not executable, (2) runs a sub-make
  `$(MAKE) BUILD=$(TEST_BUILD) KERNEL=$(TEST_BUILD)/kernel.elf ISO=$(TEST_BUILD)/axiovarn.iso CFLAGS='$(CFLAGS) $(TEST_CFLAGS)' iso`
  (ISO and KERNEL overridden explicitly so the outer exported build/axiovarn.iso is never inherited), (3) runs axv-test with
  AXV_ISO=<abs TEST_BUILD>/axiovarn.iso, AXV_BUILD=<abs BUILD>, AXV_CONFIG=<abs CONFIG> (ISO/KERNEL also the test ones, BUILD the normal one).
- Variables: TEST_BUILD ?= $(BUILD)/test, TEST_CFLAGS ?= -DAX_BOOT_TEST=1 (user CFLAGS kept, TEST_CFLAGS appended).
- Sub-make failure => "make test: building the boot-test ISO in <dir> failed (sub-make exited with status N)", make exits 2, axv-test not run.
- BOOT_TIMEOUT: not set or defaulted by us; the environment (or command line) value reaches mkiso.sh in the sub-make and axv-test untouched. Needs a line in `make help` (W01).
- build/test lives under build/, so `make clean` removes it. The .axiovarn-build marker is written by the config rule for each BUILD that has a .config; not separately verified for build/test (inside the tree it is not needed by the guard).
- NOT yet run against the real kernel/AX_BOOT_TEST (not landed); stubs only. Until the kernel supports it, expect a clear failure.
- Test: tests/make/test_boot_test_build.sh (37 checks). W07 tests that need updating for the new design: test_delegates.sh (axv-test env now the test ISO, build/test paths), test_parallel.sh (mkiso runs twice with `run test`).

## Update (smoke.sh fallback for make test)
- If tests/boot/axv-test does NOT exist (parse time `$(wildcard)`): `make test` = normal `iso` + tests/boot/smoke.sh (owner L06) with
  `-i <abs ISO> -t $(SMOKE_TIMEOUT, default 60) -l <abs BUILD>/test-run/smoke.log` (dir created), prints
  "make test: axv-test not available, using smoke.sh (banner check only)". Normal delegate env (abs paths), same exit handling
  (non-zero => make exit 2 + "tests/boot/smoke.sh exited with status N"; smoke 0 pass, 1 fail, 2 timeout; 33/124 not success).
  smoke.sh missing too => "not yet available: tests/boot/smoke.sh does not exist (owner L06)" (after the ISO build).
- If axv-test exists, even non-executable: full test-ISO flow; a non-executable one is an ERROR (no silent fallback).
- Test: tests/make/test_smoke_fallback.sh (33 checks, stubs only). Real run against real smoke.sh by me: NOT done.
- `make help` text for test (W01): "test: boot tests; uses tests/boot/axv-test on a boot-test ISO in build/test when present, else normal ISO + smoke.sh (banner only); SMOKE_TIMEOUT (60), BOOT_TIMEOUT pass through".

## Update (test-iso split)
- New target `make test-iso`: sub-make BUILD=$(TEST_BUILD) (build/test), CFLAGS = user + TEST_CFLAGS (-DAX_BOOT_TEST=1), KERNEL/ISO overridden to
  $(TEST_BUILD)/..., output build/test/axiovarn.iso. Runs nothing; works even with no axv-test. Failure: "make test-iso: building the boot-test ISO in <dir> failed
  (sub-make exited with status N)", make exits 2.
- BOOT_TIMEOUT defaults to 0 for the test-iso build only (`BOOT_TIMEOUT="${BOOT_TIMEOUT-0}"`); env or command line wins. axv-test does NOT get that default.
- `make test` (axv-test exists) = ax-axv-test-ready (fail-fast check, "not yet available/not executable (owner L08)") -> test-iso -> axv-test with
  AXV_ISO = abs build/test/axiovarn.iso, AXV_BUILD = abs BUILD, AXV_CONFIG abs. Fallback (axv-test absent) unchanged: normal iso + smoke.sh.
- Tests: tests/make/test_boot_test_build.sh now 51 checks (incl. test-iso alone, BOOT_TIMEOUT default/override, normal iso untouched by AX_BOOT_TEST).
- `make help` line for test-iso: W01.

## Update (W14 review fixes, base agent/L02 dc844c64)
1. SMOKE_TIMEOUT validated before anything slow (prerequisite ax-check-smoke-timeout): digits only, at most 4, else "make test: SMOKE_TIMEOUT must be a non-negative integer of at most 4 digits, got X", make exits 2, nothing built. BOOT_TIMEOUT (env or command line) validated in the iso recipe, test-iso and the fallback test: digits only, at most 4, else "make <t>: BOOT_TIMEOUT must be digits only (at most 4), got 'X'". Unset or EMPTY BOOT_TIMEOUT = keep config (mkiso semantics).
2. Fallback's last output line (pass or fail): "make test: SMOKE ONLY (banner check, axv-test missing)". On failure GNU make itself prints its "*** Error" trailer after it; ours is the last line of OUR output. The old notice is kept.
3. ISO override policy: an ISO OUTSIDE $(BUILD) that already exists is used AS-IS. run/debug/test(smoke) do not depend on `iso` for it, print "make <t>: using existing ISO <abs> as-is (outside BUILD=<b>, not rebuilt)", and `make iso` refuses ("refusing to rebuild existing ISO <abs>: it is outside BUILD=...") instead of overwriting. A non-existent external ISO is passed to mkiso (which enforces its own inside-BUILD rule). ISOs inside BUILD behave as before. Path comparison by $(abspath); spaces in paths unsupported.
4. Flags stamps in $(BUILD): .cflags.stamp (CC LD CFLAGS ASFLAGS LDFLAGS; kernel objects and kernel depend on it) and .isoflags.stamp (BOOT_TIMEOUT unset/value, LIMINE_DIR, LIMINE_CONF; ISO depends on it). Rewritten only when content changes (no mtime churn); content deterministic. For test-iso the sub-make has its own BUILD, so TEST_CFLAGS changes (part of its CFLAGS) rebuild the test kernel; BOOT_TIMEOUT changes rebuild only the ISO. First build after upgrading rebuilds once (no old stamp).
- Tests: tests/make/test_robustness.sh (133 checks, stubs). Real run in this worktree (build/ is gitignored): qemu_defconfig + `make iso` built; `make iso CFLAGS=-DBAR=1` recompiled all 20 kernel objects and relinked; repeat = silent no-op; BOOT_TIMEOUT=2 rebuilt the ISO; BOOT_TIMEOUT=x rejected; `make test-iso` built build/test/axiovarn.iso. Not run: real smoke/QEMU boot, real axv-test.
