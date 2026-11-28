<!-- SPDX-License-Identifier: MIT -->
# userspace/shell (dash)

Build: `BUILD=<dir> sh fetch.sh && BUILD=<dir> sh build.sh` (needs the musl sysroot). Output `$BUILD/userspace/shell/sh`.
Host test: `BUILD=<dir> sh test-host.sh` (AXV-TEST markers). HOST-TESTED only, not QEMU.

## Warning: coredumps from test-host.sh
test-host.sh does not crash dash on purpose, but a regression (for example the `kill -l` SIGSEGV fixed in
the RT-signal naming of signames.c) would make dash crash, and on Mother systemd-coredump records every crash in
`coredumpctl` (and may raise a desktop notification) even with `ulimit -c 0`. Measured on 2026-11-28:
- `RLIMIT_CORE=0` (soft and hard) does NOT prevent the entry: a real dash SIGSEGV still produced a coredumpctl entry
  ("terminated abnormally without generating a coredump"). So `prlimit --core=0` and `systemd-run -p LimitCORE=0` do not help.
- `prctl(PR_SET_DUMPABLE, 0)` inside the crashing process DOES prevent the entry (stand-in crasher: rc 139, coredumpctl
  list 227 -> 227).
- That flag does NOT survive `exec`: set to 0, then exec'd program reads PR_GET_DUMPABLE == 1. So it cannot be applied
  to dash (third-party code, exec'd) from a wrapper.
Conclusion: no wrapper protects an exec'd dash. Run test-host.sh only after a build you expect to be healthy, and check
`coredumpctl list` afterwards. Any test that crashes ON PURPOSE must set the flag in the crashing process itself.

## patches/
Empty on purpose (see patches/README).
