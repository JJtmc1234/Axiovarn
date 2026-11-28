# L02-W15 T002 integration report (2026-11-28)

Setup: scratch worktree `<scratch>/integ`, branch off agent/L02 (027dbf4), then `git merge agent/L06` (clean), `git merge agent/L08-W05` (clean). QEMU/KVM only, no physical disks. NOT re-run against agent/L08 (4657992) yet.

| Command | Exit | Result |
|---|---|---|
| make doctor | 0 | all required tools ok (clang, ld.lld, make 4.4, xorriso, qemu 11.1, OVMF, limine, KVM) |
| make qemu_defconfig | 0 | wrote .config |
| make iso | 0 | built build/axiovarn.iso (Limine BIOS+UEFI hybrid) |
| scripts/run-qemu.sh --headless --serial-file build/W15-serial.log (30 s timeout) | 124 | booted under KVM+OVMF; serial shows `Axiovarn kernel booted` and `Axiovarn fb: 1280x800 bpp=32`. Kernel never exits (no isa-debug-exit write), so timeout killed it |
| make run | not run | Makefile `run` does not pass --headless (opens a QEMU window) and expects guest exit 33; kernel never exits, so it would hang |
| make test | 2 (make error 3 from axv-test) | all 4 cases HARNESS_ERROR |
| make test ISO=<abs path> | 2 | boot-smoke, kernel-smoke, kernel-smp: CRASH (126); fixture-pass: HARNESS_ERROR (125) |

## Findings
1. Delegation bug (L02/L08): `make test` exports `AXV_ISO=build/axiovarn.iso` (relative). axv-test cases run with cwd under tests/boot/cases, so run.sh reports `not a regular file: .../tests/boot/cases/build/axiovarn.iso`. Fix: export absolute paths ($(abspath ...)) for AXV_ISO/AXV_BUILD/AXV_CONFIG, or make axv-test resolve against the invoking cwd.
2. fixture-pass looks for `tests/boot/fixtures/build/pass.img`, which was not built (fixtures need `sh tests/boot/fixtures/build.sh` first). Not run.
3. With an absolute ISO, QEMU failed at start: QMP unix socket path longer than 108 bytes (`Path must be less than 108 bytes`). My scratch dir path was deep; real repo paths may be fine but the harness should place sockets in a short temp dir, not under AXV_BUILD.
4. I could not confirm a pass via make test. Kernel does not print AXV-TEST markers yet (per L02), so a fail is expected anyway.
5. Environment: a retry with a short BUILD dir hit a disk quota error (EDQUOT) on the Claude temp volume before running; that result is lost. I deleted only my own /tmp build dir.

Logs were under build/W15-*.log in the scratch worktree (being deleted per L02; contents summarised above).
