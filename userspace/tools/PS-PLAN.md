<!-- SPDX-License-Identifier: MIT -->
# ps on Axiovarn (plan, L05-W06)

Status: step 2 DONE (axps.c, build-axps.sh): HOST-TESTED against a MOCK kernel only (11 AXV-TEST pass); the real static musl binary also runs on this Linux host and takes the ENOSYS path. Kernel side of ax_procinfo does not exist; NOT QEMU-TESTED. Archie confirmed the 4096 draft as a documented native extension.

toybox `ps` reads /proc, and Axiovarn has no procfs until T009 gives us one. So `ps` in the first image is optional and expected to print nothing useful.

## Steps
1. Now: build toybox with `ps` enabled (applets.list). It compiles, since it only needs libc. On Axiovarn it will fail to open /proc and exit non-zero. Acceptable: rootfs marks ps as optional.
2. If ax_procinfo is confirmed before procfs: write a small original `axps` (MIT, userspace/tools/axps.c), not a toybox patch. It calls `syscall(4096, after_pid, buf, bytes, 0)` through musl's generic `syscall()`, loops with the cursor (last pid), advances by each record's `size`, and prints PID PPID STATE COMM (columns like POSIX `ps -e`). It falls back to a message when the call returns -ENOSYS.
3. Install it as /bin/ps in place of the toybox applet (drop PS from applets.list then). Host test: a mock via a `-DAXPS_HOSTTEST` build that feeds fixed records, since Linux has no syscall 4096. Honest label: host-tested against a mock only, not against a kernel.
4. When procfs lands (T009), switch back to toybox ps and retire axps.

## Why not patch toybox ps
A fork of a large file for a stopgap is a maintenance cost; the draft ABI may change; 80-byte records carry no argv, so `ps -f` cannot work either way.
