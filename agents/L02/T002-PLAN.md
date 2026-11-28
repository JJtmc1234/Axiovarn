# T002 plan: top-level Makefile and Kconfig (owner L02)

Goal: `make defconfig | menuconfig | oldconfig | modules | iso | run | debug | test | clean` all work from the repo root.
Rules: every worker owns ONLY its files. Work on branch agent/L02-Wxx in your own worktree. Commit small. Keep
agents/L02-Wxx/STATE.md + HANDOFF.md current. Report to L02 only (writing, commits). Never fake results, never touch physical disks,
no publishing. Everything runs in QEMU later. Needing a change in someone else's file: message that sibling or L02, not Archie.

## Contract (other teams depend on these names, do not change without telling L02)
Make variables (all overridable on the command line / env):
  BUILD=build  KERNEL=$(BUILD)/kernel.elf  ISO=$(BUILD)/axiovarn.iso  CONFIG=.config  CC=clang  LD=ld.lld  CFLAGS (appended, not replaced)
  ARCH=x86_64  V=1 (verbose)  J=$(nproc)
Config outputs: `.config` (CONFIG_FOO=y|n|"str"|int), `build/config.mk` (same, include-able), `build/generated/ax/autoconf.h` (#define CONFIG_FOO 1).
Includes: the top Makefile does `include kernel/*/Makefile.inc` and `kernel/Makefile.inc` (L06-W01 writes those; objects land in build/).
Targets delegate:  iso -> scripts/mkiso.sh   run/debug -> scripts/run-qemu.sh   test -> tests/boot/axv-test (L08, env: AXV_ISO, AXV_BUILD, AXV_CONFIG)
Missing delegate script => a clear "not yet available (owner Lxx)" error, never a silent pass. `make test` must exit non-zero unless the harness exits 0.
Kconfig: root `Kconfig`, `configs/x86_64_defconfig`. Tool: no kconfiglib/menuconfig installed on Mother. Default = small original Python tool
scripts/axconfig.py (Kconfig subset: config, bool, int, string, default, depends on, select, help, menu, source, prompt). Do not install system packages.
Vendoring kconfiglib (ISC) only if license text is kept and L02 approves.

## Assignments
W01 Makefile: top-level Makefile skeleton, variables, include logic, help target, V=1 quiet/verbose, .PHONY, `make -j` safe.
W02 Kconfig: root Kconfig + initial options (ARCH, DEBUG, SERIAL_CONSOLE, LOG_LEVEL, TELEMETRY_LEVEL 0..9 default 0, KASLR stub, modules support), configs/x86_64_defconfig.
W03 scripts/axconfig.py parser + evaluator (+ unit tests tests/make/test_axconfig.py): defconfig, oldconfig (non-interactive keep + new defaults), writes .config.
W04 menuconfig UI in scripts/axmenuconfig.py (curses, Python stdlib) calling W03's API; nano/vi not needed. Works in a plain terminal; falls back to a readable list mode when no tty.
W05 config generators: .config -> build/config.mk and build/generated/ax/autoconf.h (scripts/genconfig.py), staleness rules so changing .config rebuilds.
W06 delegation targets iso/run/debug/test/modules/clean/distclean in make/targets.mk (included by W01), env passthrough to L08's axv-test and L06's scripts, clear errors for missing scripts.
W07 tests/make/: shell tests that run `make -n` and real `make` for each target against stub scripts, parallel make, clean, missing-delegate errors, honest exit codes. `make check-make` target.
W08 docs/build.md: how to configure/build/run/test, variables, contract. Honest list of what was and wasn't run.
W09 scripts/check-tools.sh + `make doctor`: verifies clang, ld.lld, make, xorriso, qemu-system-x86_64, OVMF path, limine; prints exactly what is missing; reads only.
W10 version stamp: scripts/version.sh + build/generated/ax/version.h (version 0.0.1-dev.N, git commit, dirty flag, config hash, build date, SOURCE_DATE_EPOCH aware) for release metadata in ROADMAP.
W11 reviews W01+W06 (run the code, written findings to L02 in agents/L02-W11/REVIEW-*.md, do not edit their files).
W12 reviews W02+W03+W04. W13 reviews W05+W10. W14 reviews W07+W09, and later integration against L06's and L08's real scripts.
W15 standby: integration run when L06 and L08 land (make iso && make run && make test in QEMU), reports honestly.

## Answers given to L06 and L08 (also contract)
- Config feeds the compiler through ONE variable: AX_CONFIG_CFLAGS = -I$(BUILD)/generated -include ax/autoconf.h. kernel/Makefile.inc appends it to its CFLAGS.
- build/ holds all output. `make clean` removes only build/. `make distclean` also removes .config (never source files).
- `make test` passes the delegate's exit code through unchanged (smoke.sh: 0 pass, 1 fail, 2 timeout; axv-test: 0 only if all pass).
- Variables handed to delegates via env: AXV_ISO, AXV_BUILD, AXV_CONFIG (=$(CONFIG)), plus ISO, KERNEL, BUILD.

## Archie scope additions (2026-11-28)
- Profiles: configs/qemu_defconfig, configs/vulcanus_defconfig, configs/mother_defconfig (plus x86_64_defconfig). `make <name>_defconfig` selects one. W02 owns them.
- oldconfig fills missing keys from defconfig and keeps existing values (non-interactive). W03 owns.
- `make modules` is a STUB: prints that there are no loadable modules yet, exits 0. W06 implements, W08 must say "stub" plainly in docs/build.md.
- Kconfig tool: small original Python tool (axconfig.py). Any imported tool needs a license check first.
- Deliver to Archie: the branch plus real output of every target run.

## Contract amendment (2026-11-28, from W06 findings)
- make cannot return a delegate's exact exit code. Any delegate failure => make exits 2 + stderr "make <t>: <script> exited with status N". Never a pass on failure. Exact codes: run the script directly.
- run/debug: run-qemu.sh exit 33 (isa-debug-exit pass) maps to success only if L06-W04 documents it as guest-pass. Never for test.
- $(ISO) depends on $(KERNEL); iso is a phony alias; run/debug/test depend on iso.
- CC/LD defaults need `ifeq ($(origin CC),default)` because make predefines CC=cc.
