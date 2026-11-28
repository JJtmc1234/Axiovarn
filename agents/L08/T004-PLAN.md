# T004 plan: automated QEMU boot test harness (owner L08)

Goal: `tests/boot/axv-test` boots an ISO/kernel in QEMU (OVMF, KVM if available), captures serial, judges pass/fail from AXV-TEST markers, enforces timeouts, leaves artifacts. Used by `make test` (L02 owns the Makefile, T002).
All code lives under tests/boot/ (plus docs/TESTING.md). Each worker owns ONLY its files, so merges never conflict. Work in your own worktree/branch (agent/L08-Wxx). Commit small. Never write to any physical disk; no real kernel exists yet (T001 is L06's), so test against fixtures.

## Serial marker format (agreed with L07, final)
Lines at column 0, no spaces inside <suite>/<case>:
  AXV-TEST BEGIN <suite>
  AXV-TEST PASS <suite>.<case>
  AXV-TEST FAIL <suite>.<case> <reason>
  AXV-TEST SKIP <suite>.<case> <reason>
  AXV-TEST END <suite> pass=<n> fail=<n> skip=<n>
Suite passes only with BEGIN and END, fail=0, END counts equal the lines seen. Missing END (crash/hang/timeout) = failure. Serial log is the source of truth; isa-debug-exit is optional extra.

## Interfaces
- runner:    tests/boot/run.sh      (W01) builds+execs the QEMU command line; honors env AXV_SERIAL_LOG, AXV_RUN_DIR
- supervise: tests/boot/supervise.py (W03) `supervise.py --timeout S --run-dir D -- <cmd...>`; exit codes: 0 ok, 124 timeout, 125 harness error, 126 guest crash/reset loop
- parser:    tests/boot/axv_parse.py (W02) `parse(text)->Result`, CLI `axv_parse.py serial.log` exit 0/1, JSON with --json
- cases:     tests/boot/cases/*.case + tests/boot/axv_case.py (W04) key=value lines: name, image, timeout, expect_suites, accel (kvm|tcg|auto), memory, smp
- entry:     tests/boot/axv-test (W05) runs cases, aggregates, report, exit code
- guard:     tests/boot/guard.py (W10) validates a qemu argv: no /dev/*, no writable drives, images readonly or -snapshot; runner must call it
- firmware:  tests/boot/firmware.sh (W11) prints OVMF CODE path and makes a per-run VARS copy in $AXV_RUN_DIR
- header:    tests/boot/include/axv_test.h (W12) freestanding C, COM1 0x3F8 output of the markers, no libc
- fixtures:  tests/boot/fixtures/ (W06) tiny boot-sector/guest programs: pass, fail, skip, no-END, hang, triple-fault, partial

## Assignments
W01 run.sh QEMU invocation (OVMF pflash, serial file, -display none, -no-reboot, optional isa-debug-exit, ISO as readonly cdrom or -kernel)
W02 axv_parse.py + unit tests (python -m unittest) for every edge: interleaved noise, CRLF, missing END, count mismatch, duplicates
W03 supervise.py timeout, process-group kill, teardown, exit codes, no zombie QEMU
W04 case format + loader + 3 example cases
W05 axv-test entry point and aggregate report (text + JSON); exit code
W06 fixtures (nasm boot sector or similar; document the build) and a build script
W07 selftest: `make -C tests/boot selftest` runs the harness on W06 fixtures and checks each outcome is classified correctly; includes negative proof (a deliberately failing fixture must make axv-test fail)
W08 run artifacts: $AXV_RUN_DIR layout (serial.log, qemu.cmdline, stderr, meta.json with git commit, image sha256, host accel, version), `latest` symlink
W09 parallel runs: unique run dirs, concurrency limit, no shared state, `-j N`
W10 guard.py + tests (must reject /dev/nvme*, /dev/sd*, writable raw drives; resolves symlinks)
W11 firmware.sh, OVMF discovery (/usr/share/edk2/x64/OVMF_CODE.4m.fd and others), per-run VARS copy
W12 axv_test.h + a tiny usage example and doc for other teams (L07 W11 will emit from tests/fs)
W13 failure diagnostics: QMP socket, on timeout dump `info registers` and last serial bytes, detect reset loops
W14 docs: docs/TESTING.md and tests/boot/README.md; the `make test` contract for L02 (T002)
W15 reviewer and integrator: lint (shellcheck, pyflakes), run everything, review every sibling commit, report problems to the author and to L08; owns tests/boot/Makefile (targets: check, selftest, test)

## Rules
Report to L08 with evidence (commit hash, command, output). Honest results only: no hardcoded passes. If an interface above must change, message the sibling owners and L08 first. Update agents/L08-Wxx/STATE.md.
