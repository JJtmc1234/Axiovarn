<!-- SPDX-License-Identifier: MIT -->
# Installer adversarial tests (T015, L09-W11)

Image files only; never a real block device. Run: `python3 test_adversarial.py`.
Scratch: `~/.cache/axiovarn/L09-W11/`, removed after each test.

Oracle: SHA-256 of every fake image before/after. A refusal that changed any
byte is a failure, regardless of what the installer reports.

## CLI contract (proposed, to agree with W02/W04/W05/W08)
- `authorize --by-id-dir D --plan P --plan-hash H --serial S --confirm=TEXT` -> JSON on stdout: `{"token":...}` exit 0, or `{"refused":"CODE"}` exit 3.
- `apply --by-id-dir D --plan P --token T` -> `{"ok":true}` or `{"refused":"CODE"}` exit 3.
- Fake disk: `X.img` plus `X.img.meta.json` `{serial, protected, protected_ranges}`; `D/nvme-*_SERIAL` symlinks stand in for /dev/disk/by-id. Adapt to W02's format when published.
- Point at a real implementation with `INSTALLER_CMD="path/to/installer"`. Without it the suite runs against `refmodel.py`.

## Evidence level
Without INSTALLER_CMD: HARNESS SELF-TEST against `refmodel.py` (a model written by this worker, not the installer). It proves the tests can pass and can fail (mutation check in REPORT.md). It is NOT evidence about the real installer.

## Coverage (INV ids from docs/installer/00-overview.md, W01)
| Class | Tests | INV |
|---|---|---|
| erase without auth | TestNoAuthorization | INV-07, 08, 09 |
| wrong serial | TestWrongSerial, TestProtectedDisk | INV-02, 09 |
| whole disk / ranges | TestWholeDiskAndRanges | INV-06 |
| stale plan hash | TestPlanHash | INV-11, 18 |
| TOCTOU (between phases) | TestToctou | INV-04 (also TST-FS-4 swapped image/serial; INV-56) |
| symlinks, hardlink, loop | TestSymlinks | INV-05 |
| kernel name swap | TestNameSwap | INV-02 |

## Suites and how to run
- `test_adversarial.py` CLI-contract tests vs `refmodel.py` (HARNESS SELF-TEST only), or a real installer via `INSTALLER_CMD`.
- `test_real_components.py` against W04 authparse, W05 plan.py, W08 wguard (built to a scratch .so).
- `test_integration_fakedisk.py` W02 fake disks -> W05 plan -> W08 guard -> `mkfakedisk verify`.
Component dirs: `W02_DIR W04_DIR W05_DIR W08_DIR` (defaults to sibling worktrees; for evidence use `git archive` of the committed tips).
A missing component FAILS. Any skip prints SKIPPED, is not a pass and exits 1 unless `--allow-skip`. Fake-disk sidecar is W02's `NAME.json` (see docs/installer/02-fake-disks.md); `test_adversarial.py` still uses its own `X.img.meta.json` model.
- `test_driver.py` the same attack classes against W04's real `apply_driver.py` (DRIVER_DIR; about 250 s, it compiles the guard per run). The driver has its own contract (per-operation `--confirm`, no token), so `INSTALLER_CMD` still targets test_adversarial's token contract only; use test_driver.py for the driver.
