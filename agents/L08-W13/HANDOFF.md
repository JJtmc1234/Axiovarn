# L08-W13 HANDOFF

diag.py: `dump` (regs, status, serial tail on timeout) and `watch` (reset loop / triple fault / panic verdict).
W01 must add to QEMU args: -qmp unix:$AXV_RUN_DIR/qmp.sock,server=on,wait=off -no-reboot -d cpu_reset,guest_errors -D $AXV_RUN_DIR/qemu.log
W03 should run `diag.py dump --run-dir D` on timeout before killing QEMU, and may run `diag.py watch` as sidecar (exit 126 = guest crash).
Test: python3 -m unittest tests/boot/test_diag.py
Long run dirs: unix socket path must be <108 bytes. If so, run.sh should put the socket at a short path (e.g. /tmp/axv-<sha1(rundir)[:12]>.sock) and write it to $AXV_RUN_DIR/qmp.path. diag.py reads qmp.path first, then qmp.sock, or --socket.
`watch` must start alongside QEMU (supervise). If QEMU already exited, watch falls back to qemu.log ("Triple fault") and still exits 126.
