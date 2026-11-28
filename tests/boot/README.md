<!-- SPDX-License-Identifier: MIT -->
# tests/boot

QEMU boot test harness (T004, owner L08). Full documentation with per-section status
(VERIFIED or PLANNED): docs/TESTING.md. Everything runs inside QEMU, headless, with read-only images.

## Quick start (verified 2026-11-28 on agent/L08 92fcc193)
    make defconfig                      # once
    make test                           # builds build/test ISO, runs axv-test on tests/boot/cases
    make -C tests/boot test             # lint, unit tests, selftest on fixtures (about 4 minutes)
    AXV_ISO=/abs/path/axiovarn.iso tests/boot/axv-test tests/boot/cases/kernel-smoke-uefi.case

Exit codes of axv-test: 0 all pass, 1 any fail, 2 any timeout, 3 harness error. `make test` exits 2
on any non-zero axv-test exit and prints the real status on stderr. A single UEFI timeout can be the
known OVMF/KVM firmware hang (check the `note` field with `--json`); report it, do not hide it.

## Layout
| File | Purpose |
|---|---|
| axv-test | entry point, aggregate report, exit code |
| run.sh, firmware.sh | build and exec the QEMU command line, OVMF discovery |
| guard.py | rejects unsafe QEMU argv (devices, writable drives, non-headless) |
| supervise.py, diag.py | timeouts, teardown, timeout diagnostics |
| axv_parse.py | parses AXV-TEST serial markers |
| axv_case.py, cases/ | case files and loader |
| axv_artifacts.py, axv_parallel.py | run dirs, parallel runs |
| fixtures/ | tiny boot-sector guests for selftest (`fixtures/build.sh`, needs GNU as/ld) |
| selftest.sh | classifies every fixture, with a negative proof |
| include/axv_test.h, examples/ | guest-side marker output. Guest code: never run it as a host process |
| Makefile | check, selftest, test |
