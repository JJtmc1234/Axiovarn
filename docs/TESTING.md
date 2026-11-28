<!-- SPDX-License-Identifier: MIT -->
# Axiovarn testing

Status: maintained by L08-W14; each section has its own status line. Last verified on main a8ba67e1.
Verified against agent/L08-W05 7ae27a83 (not yet merged to main) run from a scratch copy. Every
section carries a status line. "PLANNED" means the plan defines it but I have not verified an
implementation. Statuses change to "VERIFIED" only after I run the command and record the output. See tests/boot/README.md.

All OS tests run inside QEMU (KVM when available). Never test on Mother's hardware and never give
QEMU a physical disk.

## Serial marker format
Status: FINAL (agreed by L08 and L07). Parser (axv_parse.py, W02) VERIFIED: its unit tests pass and
its CLI printed `RESULT: OK` on a well-formed log. Emitter (axv_test.h, W12): see Writing a suite.

The guest writes these lines to the serial port (COM1), each starting at column 0. `<suite>` and
`<case>` contain no spaces.

    AXV-TEST BEGIN <suite>
    AXV-TEST PASS <suite>.<case>
    AXV-TEST FAIL <suite>.<case> <reason>
    AXV-TEST SKIP <suite>.<case> <reason>
    AXV-TEST END <suite> pass=<n> fail=<n> skip=<n>

A suite passes only if all of these hold:
- BEGIN and END both appear.
- `fail=0` in END.
- The END counts equal the PASS/FAIL/SKIP lines actually seen.

A missing END (crash, hang, timeout) is a failure. The serial log is the source of truth.
`isa-debug-exit` is an optional extra, never the verdict. Other serial output (kernel log lines) may be
interleaved; only lines matching the format count.

## Writing a suite
Status: header API read from `tests/boot/include/axv_test.h` and `README-axv_test.md`. The marker
output was checked once on the host with `-DAXV_TEST_PUTC=putchar` (see Safety note below).
Running a guest suite inside QEMU through this header is PLANNED (not run by me).

Guest code is freestanding C, no libc. Include `tests/boot/include/axv_test.h` (it writes to COM1,
0x3F8):

    axv_test_ctx t;
    axv_test_begin(&t, "vfs");              // AXV-TEST BEGIN vfs (also inits COM1)
    AXV_CHECK(&t, "open_root", root != 0);  // PASS, or FAIL with the condition text
    axv_test_pass(&t, "mkdir");
    axv_test_fail(&t, "rename", "got -5");
    axv_test_skip(&t, "ext4", "not built");
    int rc = axv_test_end(&t);              // AXV-TEST END vfs pass=2 fail=1 skip=1

`axv_test_end` returns 0 only if no case failed. Always call it, because a missing END is a failure.
Names are sanitized to `[A-Za-z0-9_.-]`, reasons are one line, and the END counts come from the calls
made. If you print other text to the serial port, call `axv_test_dirty()` afterwards so the next marker
starts at column 0. Overrides (define before including): `AXV_TEST_PUTC(c)`, `AXV_TEST_COM1_BASE`,
`AXV_TEST_NO_UART_INIT`, `AXV_TEST_SPIN_LIMIT`. Guest build flags: `-ffreestanding
-fno-stack-protector -fno-pie -mno-red-zone`. Example: `tests/boot/examples/axv_test_example.c`.

Safety note: this header does port I/O on x86. NEVER run guest code as a host process. It faults
(SIGSEGV, core dump, a crash popup on JJ's desktop); I caused exactly that on 2026-11-28 by building the
example for the host without `-DAXV_TEST_PUTC=putchar`. Run guest code only inside QEMU with
`-display none`.

## Running
Status: VERIFIED on fixtures and the kernel ISO (details below). First pass was against
agent/L08-W05 7ae27a83 from a `git archive` copy; the smoke and make results are from agent/L08 92fcc193.

    tests/boot/axv-test [--json] [-j N|auto] [--run-dir D] [--list] <case.case|dir>...
    tests/boot/axv-test --image IMG [--name N] [--timeout S] [--expect-suite S]
                        [--expect-banner TEXT] [--accel kvm|tcg|auto] [--memory M] [--smp N]
                        [--firmware bios]

Cases live in `tests/boot/cases/*.case` as `key=value` lines: `name`, `image`, `timeout`,
`expect_suites`, `expect_banner`, `accel` (kvm|tcg|auto), `firmware` (uefi|bios), `memory`, `smp`.
A case needs `expect_suites` or `expect_banner`; with none it is a harness error. Banner-only cases
ignore AXV-TEST lines. `image=${AXV_ISO}` style variables are expanded from the environment, and an
unset one is a harness error.

Newer case keys (verified on main a8ba67e1 with the fixture cases in `tests/boot/cases/fixtures/`,
which are not in the default set and need `tests/boot/fixtures/build.sh` first; I ran each with
`axv-test --run-dir <scratch> <case>` and got rc 0):
- `devices=virtio-blk`: closed list (only `virtio-blk`; unknown, duplicate and empty entries are case
  errors). axv-test passes `--device NAME` to run.sh. Example `fixture-virtio-blk.case`: PASS (ok).
- `expect_exit=debug`: judge only after QEMU exits through isa-debug-exit with status 33. Example
  `fixture-exit-debug.case`: PASS (banner-only smoke: banner seen).
- `expect_result=fail` plus `fail_marker=<text>` (each requires the other): negative control. The case
  passes only if the guest really fails and the marker is on serial. Example `fixture-control.case`:
  PASS (negative control failed as expected (guest exited with code 35 (expected 33)); fail_marker
  'userspace: /init not found' seen), with `control: ok (underlying: fail)`.
- `fixture-pass.case`: PASS (ok).

run.sh (verified with `--dry-run` and `fixture-virtio-blk`):
- KVM defaults to `kernel_irqchip=split` (the command line contains `-machine q35,accel=kvm,kernel_irqchip=split`).
  `--irqchip default` (or `AXV_IRQCHIP=default`) removes the option. TCG never gets the option. This is a
  documented workaround, not a fix: with QEMU's in-kernel irqchip, UEFI boots of the test ISO sometimes
  hang with the Limine menu showing (about 13% of runs per run.sh's own comments, from W05/L02/L08-W01
  evidence; 0/90 hangs vs 4/30 with split). I have not measured that rate myself. See the
  `suspected_firmware_hang` note under Exit codes.
- `--device virtio-blk` attaches a private 8M zeroed raw image `vd0.img` in `$AXV_RUN_DIR` with
  `snapshot=on` plus `virtio-blk-pci`. An unknown name prints `run.sh: unknown --device 'nvme'; allowed: virtio-blk`
  and exits 125. Note that even `--dry-run` creates `vd0.img` in the run dir.

Flake matrix (T037; `flake_matrix.py` and `flake_report.py`), what I ran:

    python3 tests/boot/flake_matrix.py --iso <iso> --firmware bios --accel tcg --smp 1 --ram 256M \
        --repeats 2 --case tests/boot/cases/kernel-smoke-bios.case --out <scratch>/fm
    python3 tests/boot/flake_report.py <scratch>/fm/results.jsonl

Result: 2 planned runs, both pass, `stopped=done`; the report is Markdown with a per-cell table and
Wilson 95% intervals (2 of 2 gives 34.2% to 100.0%, so two runs prove nothing about flakiness), plus
sections "Default vs split irqchip", "Suspected firmware hangs" and "Failing runs". The matrix needs an
ISO even for a fixture case (`set AXV_ISO or --iso`, otherwise it exits with that message), runs
strictly sequentially, and `--dry-run` prints the plan (a default full matrix is 9 cells for bios/tcg).
Not run by me: kvm cells and the irqchip A/B comparison, `--merge`, `--history`, `--max-runs` and
`--max-disk` stops. Those are PLANNED.

Verified by running: `--list`; no arguments (runs the default cases, all four reported
HARNESS_ERROR because no ISO exists yet, exit 3); a nonexistent case file (exit 3); the unit tests
`test_axv_entry`, `test_axv_parse`, `test_axv_case`, `test_axv_artifacts` (98 of 99 pass; the one
error, `test_meta_contents`, needs a real git checkout and failed only because my copy had no `.git`).

Also verified: W07's `tests/boot/selftest.sh` on real QEMU/KVM (needs only GNU as/ld/objcopy for the
W06 fixtures, built by `tests/boot/fixtures/build.sh`). Result: 10 ok, 0 failed, plus the negative
proof (the selftest rejects an axv-test that always says pass). Fixture to outcome to exit code:
pass 0, skip 0, exit-ok 0, fail 1, exit-fail 1, badcount 1, triple-fault 1, no-end 2, partial 2,
hang 2. The fixture images are boot sectors run with `-drive ...,readonly=on,if=floppy`.

Kernel ISO smoke cases, verified on agent/L08 92fcc193 merged into my branch, 2026-11-28. Build the
test ISO (needs a config first (`make all` or `make defconfig`), otherwise the kernel build fails with
`'ax/autoconf.h' file not found`):

    BUILD=$HOME/.cache/axiovarn/build-test CFLAGS=-DAX_BOOT_TEST=1 scripts/build-kernel.sh
    BUILD=$HOME/.cache/axiovarn/build-test BOOT_TIMEOUT=0 scripts/mkiso.sh
    AXV_ISO=<abs path to axiovarn.iso> tests/boot/axv-test --run-dir <dir> tests/boot/cases/kernel-smoke-uefi.case

Results: kernel-smoke-uefi 4 runs, all PASS rc 0; kernel-smoke-bios 4 runs, all PASS rc 0;
kernel-smp (smp=4, kvm, uefi) 2 PASS and 1 TIMEOUT. The TIMEOUT run dir held 985 bytes of serial that
were only terminal escapes (no Limine text) and a `diag.json` verdict "ok" with the VM still running.
That matches the known OVMF/KVM hang (see `suspected_firmware_hang` under Exit codes). Treat a
single UEFI timeout as flaky firmware, not a kernel failure, but report it; do not mask it. I did not
measure the hang rate beyond what is listed here.

Top-level `make test` (needs `make defconfig`; I used `make BUILD=<dir under ~/.cache> test`): it
builds the boot-test ISO in `$BUILD/test` and runs axv-test over `tests/boot/cases`. First run:
bios PASS, uefi TIMEOUT (the hang above), smp PASS, `axv-test: 4 case(s): 3 pass, 1 timeout`,
`make test: tests/boot/axv-test exited with status 2`, make exit 2. Second run: all 4 cases PASS
(boot-smoke banner-only, bios, uefi, smp), make exit 0. So the failure path and success path of
the wrapper are both verified.

`make -C tests/boot test` runs `check` (shellcheck and pyflakes on the listed files, then the unit
tests) and then `selftest`. The log shows 231 unit tests OK (skipped=1), selftest 10 ok, 0 failed, the
negative proof ok, and no make `***` error line. I did not capture the shell exit status itself.

`--run-dir D` is the BASE dir. axv-test makes one subdir per case under it and a relative `latest`
symlink in D pointing at the last case's dir. The JSON has `run_base` plus each case's absolute
`run_dir`.

Environment overrides `AXV_RUN_SH` and `AXV_SUPERVISE` replace the runner and supervisor. axv-test
prints a WARNING that this bypasses guard.py's disk-safety checks. Use them in tests only.

## Artifacts
Status: VERIFIED for the files listed below. `meta.json` is not produced (see below).

The default run base is `${AXV_BUILD:-build}/test-run/` (override with `AXV_RUN_BASE`, or `--run-dir`).
W08's allocator is the only one that creates run dirs, named `<UTC timestamp>-<case>-<pid>/`.

Seen in a real run dir (the pass fixture): `job.json`, `qemu.cmdline`, `qemu.log`, `qmp.path`,
`serial.log`, `stderr`, `stdout.log`, `supervise.json`. A `latest` symlink in the base dir points at
the newest run. `meta.json` (git commit, image sha256, host accel, version) is described in
`axv_artifacts.py` but was NOT present in any run dir I looked at on 92fcc193 (fixtures, smoke
cases, make test), so treat it as not produced. Smoke-case run dirs also contain `OVMF_VARS.fd`
(per-run firmware vars copy) and, after a timeout, `diag.json`, `regs.txt`, `serial-tail.txt`,
`status.txt`. I asked W08 whether `meta.json` is still intended; no answer yet. `$AXV_SERIAL_LOG` overrides the serial
log path.

## Exit codes
Status: axv-test codes 0, 1, 2 and 3 VERIFIED on fixtures (selftest) and bad-case runs. The
`note` values and supervise.py's own codes were not exercised by me.

axv-test: 0 all pass, 1 any fail (including guest crash), 2 any timeout, 3 harness error (bad case,
missing image, no expectation, any harness bug). Precedence 3 over 2 over 1.
supervise.py (W03): 0 ok, 124 timeout, 125 harness error, 126 guest crash or reset loop.
axv_parse.py CLI: 0 pass, 1 fail.

JSON report (`--json`, schema 1): per case `name`, `outcome` (pass|fail|timeout|crash|harness_error),
`reason`, `exit_code`, `duration_s`, `run_dir`, `suites`, `problems`, `note`. `note` is null unless:
supervise.py (W03) details: `--done-grace S` (axv-test passes 2): after the last END marker the guest
gets S seconds to exit by itself so an isa-debug-exit failure (QEMU exit 35) is read by its real
status; only a command still running after the grace is torn down and counted done. axv-test accepts
isa-debug-exit codes 0 and 33; any other exit is 126 (guest crash). Exit 128+N means the supervisor
itself got signal N. A child exit of 125 passes through as 125. (Read from the supervise.py docstring
and axv-test source; the selftest exit-ok/exit-fail fixtures exercise the 33 and 35 paths.)

JSON `note` values:
- `completed_before_timeout_kill`: all expected output was seen but QEMU had to be killed by the
  timeout. The result is judged by the log.
- `suspected_firmware_hang rip=0x<RIP>`: a UEFI case timed out with no banner, under 200 bytes of
  serial after stripping escapes and no Limine text. The outcome stays TIMEOUT (exit 2), with no
  automatic retry, and is never a pass. W01 is investigating the OVMF/KVM hang.

## Safety
Status: VERIFIED. I ran `tests/boot/guard.py -- qemu-system-x86_64 ...` (guard only inspects argv; it
never opens any path and never starts QEMU). Real output:

    -display none -drive file=/dev/fakedisk0,format=raw,readonly=on
      guard: REJECTED: argument mentions /dev: 'file=/dev/fakedisk0,format=raw,readonly=on'
      guard: REJECTED: device path /dev/fakedisk0                                   (rc=1)
    -display none -drive file=<iso>,format=raw                  (writable)
      guard: REJECTED: writable drive (needs readonly=on or snapshot): -drive file=<iso>,format=raw   (rc=1)
    -display gtk -drive file=<iso>,format=raw,readonly=on
      guard: REJECTED: -display 'gtk' not allowed: only "-display none"
      guard: REJECTED: no explicit headless display: pass "-display none" (or -nographic)   (rc=1)
    -drive file=<iso>,format=raw,readonly=on                    (no display option)
      guard: REJECTED: no explicit headless display: pass "-display none" (or -nographic)   (rc=1)
    -display none -drive file=<symlink to /dev/null>,format=raw,readonly=on
      guard: REJECTED: device path <symlink> (resolves to /dev/null)               (rc=1)
    -display none -drive file=<iso>,format=raw,readonly=on      (allowed, rc=0, no output)

The runner passes every QEMU command line through guard.py before exec. Policy, from its docstring:
no `/dev` or `/proc` paths and no device nodes (symlinks resolved), every drive read-only or
snapshotted (a writable pflash only inside the per-run dir), no host passthrough (host_device, vfio,
usb-host, nvme...), and headless only. Limit: it sees only the command line, not later QMP commands.
The /dev/fakedisk0 name above was only a test string; guard never opens it.

Newer rules, verified on main a8ba67e1 (2026-11-28), scratch under `~/.cache/axiovarn/L08-W14`:

    -display none -serial file:/dev/null            allowed (rc=0)
    -display none -serial /dev/null                 allowed (rc=0)
    -display none -serial file:/dev/null.evil
      guard: REJECTED: argument mentions /dev: 'file:/dev/null.evil'
      guard: REJECTED: device path /dev/null.evil                                  (rc=1)
    -display none -semihosting
      guard: REJECTED: semihosting lets the guest read/write host files: '-semihosting'   (rc=1)
    -display none -semihosting-config enable=on,target=native
      guard: REJECTED: semihosting lets the guest read/write host files: '-semihosting-config'   (rc=1)
    -display none -drive file=<regular file>,format=raw,snapshot=on     allowed (rc=0)
    -display none -drive file=<symlink to /dev/null>,format=raw,snapshot=on
      guard: REJECTED: snapshot drive file is not a regular file: -drive file=<symlink>,format=raw,snapshot=on
      guard: REJECTED: device path <symlink> (resolves to /dev/null)               (rc=1)
    -display none -drive file=<directory>,format=raw,snapshot=on
      guard: REJECTED: snapshot drive file is not a regular file: ...              (rc=1)

So: the real `/dev/null` is allowed only as the entire value of -serial, -monitor, -debugcon or
-parallel (I ran only the -serial forms; the other three are from the guard.py docstring), any
semihosting option is rejected, and a snapshotted drive must be a regular file.

## `make test` contract (for L02, T002)
Status: VERIFIED (success and failure paths, see Running). Contract confirmed by L08.

- `make test` calls `tests/boot/axv-test` and nothing else harness-specific.
- It exits 0 only if every case passes. Any non-zero exit (1 fail, 2 timeout, 3 harness error) must fail `make test`.
- Per L08, `make test` itself exits 2 on any non-zero axv-test exit and prints
  `make test: <script> exited with status N` to stderr. It never passes unless axv-test exits 0.
  Verified: exit 2 and the stderr line on a run where one UEFI case timed out.
- The precise codes (1 fail, 2 timeout, 3 harness error) come from running `tests/boot/axv-test`
  directly. Through `make test`, all failures look like 2; read the stderr line for N.
- The Makefile does not parse serial output itself.
- It builds a separate boot-test ISO in `$BUILD/test` (`-DAX_BOOT_TEST=1`, `BOOT_TIMEOUT=0`), needs
  `make defconfig` done first, and runs axv-test over `tests/boot/cases`. If axv-test is missing it
  falls back to smoke.sh (banner check only), per `make help`; I did not run that fallback.
- Artifacts live under the run directory; the Makefile does not delete them.

## Not on main yet
Status: PLANNED. I looked for these on main a8ba67e1 and did not find them, so I have not run or
documented their usage:
- `make lint-repo`, `lint_runners.py`, `lint_dumpable.py`: `make -n lint-repo` fails with
  "No rule to make target 'lint-repo'". A `tests/boot/lint_dumpable.py` exists on branch
  `agent/L08-W03-lint` (not main).
- `run_unit.py` (unit tests with a private temp dir under `~/.cache/axiovarn`) exists only on
  `agent/L08-W15-unit-tmp` (c3805a04). Until it lands, I ran unit tests with `TMPDIR=<scratch>`:
  `python3 -m unittest test_axv_case test_axv_devices test_axv_control test_guard test_run_sh
  test_axv_test_h test_flake_matrix test_flake_report` gave 166 tests OK in 29 s, and the scratch temp dir was
  empty afterwards. That does not prove no test writes elsewhere.
- Python version: I ran everything with Python 3.14.8. L08 mentioned a requirement of Python 3.11 or
  newer because of `Popen(process_group=)`, but main's `supervise.py` uses `start_new_session=True`
  and I found no `process_group` use. So the minimum Python version is unverified; I did not test an
  older interpreter.
