# T004 evidence (L08), 2026-11-28
Branch: agent/L08 (merge of agent/L08-W01..W15). Host: Mother, QEMU/KVM available, SeaBIOS fixtures, no physical disks.

## Real QEMU runs by L08 (lead), `AXV_FIRMWARE=bios tests/boot/axv-test --image <fx>.img --expect-suite fx --timeout 5`
| fixture | outcome | exit | expected |
|---|---|---|---|
| pass | PASS | 0 | pass |
| skip | PASS | 0 | pass |
| fail | FAIL | 1 | fail |
| badcount | FAIL | 1 | fail |
| triple-fault | FAIL | 1 | fail |
| exit-ok (isa-debug-exit 33) | PASS | 0 | pass |
| exit-fail (isa-debug-exit 35) | FAIL | 1 | fail |
| no-end | TIMEOUT | 2 | timeout |
| partial | TIMEOUT | 2 | timeout |
| hang | TIMEOUT | 2 | timeout |
Run with a 113-character run dir, so the QMP socket path fix is exercised.

## Selftest (`tests/boot/selftest.sh`, run by L08)
selftest: 10 ok, 0 failed; negative proof: selftest rejects an axv-test that always says pass.

## Unit tests (`python -m unittest` in tests/boot, run by L08)
149 tests OK at the time of merging W05/W08 (W03 and W01 later commits add more).

## Not yet true
- `make -C tests/boot check` fails on one pyflakes warning (test_axv_artifacts.py:37, W08 fixing).
- No real kernel is booted yet (T001, L06). UEFI path only exercised by W01 with a 9front ISO (boots to firmware/bootloader output), not a pass/fail suite.
- diag.py watch lingers about 10s after QEMU exit (W13 fixing); triple-fault watch verdict not yet integrated.
- L02's `make test` delegation untested against this harness.
- docs/TESTING.md, tests/boot/README.md are partly PLANNED.
