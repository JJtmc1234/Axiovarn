# L02-W15 T002 integration report, run 2 (2026-11-28)

Setup: scratch worktree under ~/.cache/axiovarn/L02-W15 (not /tmp), branch scratch/L02-W15-integ2 = agent/L02 (a781d07) + merge agent/L06 + merge agent/L08 (3187a7e) + agent/L02-W06 and agent/L02-W05 (both already up to date, no new W06 commit). All merges clean. Tree grepped for the disk serial: 0 hits. QEMU/KVM only, no physical disks.

| Command | Exit | Result |
|---|---|---|
| make doctor | 0 | all required tools ok |
| make qemu_defconfig | 0 | .config written |
| make iso | 0 | build/axiovarn.iso built |
| scripts/run-qemu.sh --headless --serial-file build/W15-serial.log (30 s timeout) | 124 | serial: `Axiovarn kernel booted`, `Axiovarn fb: 1280x800 bpp=32`. Exit 124 = my timeout, kernel never exits |
| make test | 2 (axv-test 3) | 4/4 HARNESS_ERROR (125) |
| make test ISO=<abs> BUILD=<abs> (diagnostic) | 2 | boot-smoke, kernel-smoke, kernel-smp: TIMEOUT (60/60/90 s); fixture-pass: HARNESS_ERROR |
| make run HEADLESS=1 | not run | HEADLESS option has not landed (no match in Makefile or make/) |

## Findings
1. Still open: `make test` passes relative AXV_ISO (build/axiovarn.iso); cases run from tests/boot/cases, so stderr says `run.sh: not a regular file: <wt>/tests/boot/cases/build/axiovarn.iso`. No fix on agent/L02 yet (only `ax_c := $(abspath $(CONFIG))` is absolute).
2. With absolute ISO/BUILD the harness really boots QEMU (qemu.log, serial.log, regs.txt per run dir) and cases time out. Expected: the kernel prints no AXV-TEST markers yet. That is a real timeout, not a pass.
3. The earlier QMP "path too long" error did not recur with the shorter ~/.cache path.
4. fixture-pass fails: tests/boot/fixtures/build/pass.img is missing, so `make test` does need fixtures built, despite L08's note. Not investigated further.
5. No pass was observed in any test.
