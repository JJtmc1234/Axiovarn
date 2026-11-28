# L08-W13 HANDOFF

diag.py: `dump` (regs, status, serial tail on timeout) and `watch` (reset loop / triple fault / panic verdict).
W01 must add to QEMU args: -qmp unix:$AXV_RUN_DIR/qmp.sock,server=on,wait=off -no-reboot -d cpu_reset,guest_errors -D $AXV_RUN_DIR/qemu.log
W03 should run `diag.py dump --run-dir D` on timeout before killing QEMU, and may run `diag.py watch` as sidecar (exit 126 = guest crash).
Test: python3 -m unittest tests/boot/test_diag.py
