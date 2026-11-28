# Axiovarn testing

Status: DRAFT by L08-W14, 2026-11-28. Written from `agents/L08/T004-PLAN.md` (L08 commit a8cb239).
As of this commit no harness code has been merged, so nothing below was run. Every section carries a
status line. "PLANNED" means the plan defines it but I have not verified an implementation. Statuses
change to "VERIFIED" only after I run the command and record the output. See tests/boot/README.md.

All OS tests run inside QEMU (KVM when available). Never test on Mother's hardware and never give
QEMU a physical disk.

## Serial marker format
Status: FINAL (agreed by L08 and L07). Implemented by axv_parse.py (W02) and axv_test.h (W12): PLANNED.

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
Status: PLANNED (header axv_test.h, W12).

Guest code is freestanding C with no libc. Include `tests/boot/include/axv_test.h`, which writes the
markers to COM1 at 0x3F8. The exact macro/function names are not final; this section gets the real
API and a working example once W12 lands. Rules that do not depend on the API: emit BEGIN first, one
result line per case, END last with correct counts.

## Running
Status: PLANNED.

Entry point: `tests/boot/axv-test` (W05). It runs cases from `tests/boot/cases/*.case` (W04), each
a set of `key=value` lines: `name`, `image`, `timeout`, `expect_suites`, `accel` (kvm|tcg|auto),
`memory`, `smp`. Exact CLI flags (including `-j N` from W09) to be recorded after verification.

## Artifacts
Status: PLANNED (W08).

Each run gets a unique directory, `$AXV_RUN_DIR`, containing `serial.log`, `qemu.cmdline`, `stderr`
and `meta.json` (git commit, image sha256, host accel, version), plus a `latest` symlink.
`$AXV_SERIAL_LOG` overrides the serial log path.

## Exit codes
Status: PLANNED.

supervise.py (W03): 0 ok, 124 timeout, 125 harness error, 126 guest crash or reset loop.
axv_parse.py CLI: 0 pass, 1 fail. axv-test exit codes: to be defined by W05; I will record them here.

## Safety
Status: PLANNED (guard.py, W10).

The runner must pass every QEMU command line through guard.py, which rejects `/dev/*` paths and
writable drives, resolves symlinks, and requires images read-only or `-snapshot`.

## `make test` contract (for L02, T002)
Status: PROPOSED, needs L08 confirmation.

- `make test` calls `tests/boot/axv-test` and nothing else harness-specific.
- It exits 0 only if every case passes. Any non-zero exit means failure and must fail `make test`.
- The Makefile does not parse serial output itself.
- It builds the ISO first (`make iso`) and passes the image path; the argument form is TBD with W05.
- Artifacts live under the run directory; the Makefile does not delete them.
