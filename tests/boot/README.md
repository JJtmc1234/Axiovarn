# tests/boot

QEMU boot test harness (T004, owner L08). Status: DRAFT by L08-W14. No harness code existed when
this was written, so nothing here is verified. Full details and per-section status: docs/TESTING.md.

## Layout (planned)
| File | Owner | Purpose |
|---|---|---|
| run.sh | W01 | builds and execs the QEMU command line |
| axv_parse.py | W02 | parses AXV-TEST markers |
| supervise.py | W03 | timeouts, process-group kill |
| cases/, axv_case.py | W04 | case files and loader |
| axv-test | W05 | entry point, aggregate report, exit code |
| fixtures/ | W06 | tiny guest programs for self-tests |
| Makefile | W15 | check, selftest, test |
| guard.py | W10 | rejects unsafe QEMU argv |
| firmware.sh | W11 | OVMF discovery, per-run VARS copy |
| include/axv_test.h | W12 | guest-side marker output |

## Quick start
To be filled in after the entry point exists and I have run it.
