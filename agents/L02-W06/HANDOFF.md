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
