#!/bin/sh
# SPDX-License-Identifier: MIT
# QEMU tests for the klog panic path and timestamps (T011 follow-up, L14-W04).
# Builds three kernels in a scratch dir, boots two of them headless through scripts/run-qemu.sh
# (-display none, serial to a file, 60 s timeout, ISO only: no physical disk), and judges the
# captures with check_followup.py. Test hooks are default-OFF defines in kernel/log/klog.c:
#   AX_KLOG_PANIC_TEST  deliberate ax_panic after the dump + a JSONL copy of the panic tail
#   AX_KLOG_TS_TEST     klog_set_clock(ax_refclk_ns) and an explicit ax_clock_init() near the end
# Needs `make defconfig` in the tree first. Exit codes are from QEMU itself, never faked.
# Usage: tests/klog/qemu_followup.sh
set -u
cd "$(dirname "$0")/../.."
[ -f .config ] || { echo "qemu_followup: no .config; run 'make defconfig' first" >&2; exit 66; }
B=${AX_TEST_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$B" || exit 2
d=$(mktemp -d "$B/klogfu.XXXXXX") || exit 2
trap 'rm -rf "$d"' EXIT
fail=0
base="-DAX_BOOT_TEST=1 -DCONFIG_KLOG_DEBUG=1 -DAX_KLOG_TS_TEST=1"
build() { # name testcflags
  make test-iso TEST_BUILD="$d/$1" TEST_CFLAGS="$2" J=8 >"$d/$1.build.log" 2>&1 || { echo "AXV-TEST FAIL klog_followup.build_$1 # see build log"; tail -5 "$d/$1.build.log"; fail=1; return 1; }
  echo "AXV-TEST PASS klog_followup.build_$1"
}
run() { # name -> sets rc_$1, serial in $d/$1.log
  timeout -s TERM 90 scripts/run-qemu.sh --iso "$d/$1/axiovarn.iso" --display none --serial-file "$d/$1.log" 2>"$d/$1.err"
  eval "rc_$1=$?"
}
judge() { python3 -I tests/klog/check_followup.py "$@" || fail=1; }

build panic "$base -DAX_KLOG_PANIC_TEST=1" || exit 1
build control "$base" || exit 1
# Default build: no test defines at all. make all builds BUILD/kernel.elf.
make all BUILD="$d/default" J=8 >"$d/default.build.log" 2>&1 && echo "AXV-TEST PASS klog_followup.build_default" \
  || { echo "AXV-TEST FAIL klog_followup.build_default"; fail=1; }

run panic; run control
echo "# QEMU exit codes (from scripts/run-qemu.sh): panic kernel = $rc_panic (want 35), control kernel = $rc_control (want 33)"
echo "# 35 = isa-debug-exit value 0x11 (test fail, written by ax_panic under AX_BOOT_TEST); 33 = 0x10 (pass, bootcheck_finish)"
judge panic "$d/panic.log" --exit "$rc_panic" --expect-exit 35
judge control "$d/control.log" --exit "$rc_control" --expect-exit 33
judge ts "$d/control.log" --exit "$rc_control" --expect-exit 33

# Static negative control: the trigger text is only in the trigger kernel, never in a default kernel.
if [ -f "$d/default/kernel.elf" ] && [ -f "$d/panic/kernel.elf" ] && [ -f "$d/control/kernel.elf" ]; then
  grep -aqF "klog panic test trigger" "$d/panic/kernel.elf"   && echo "AXV-TEST PASS klog_followup.trigger_string_in_panic_kernel"   || { echo "AXV-TEST FAIL klog_followup.trigger_string_in_panic_kernel"; fail=1; }
  grep -aqF "klog panic test trigger" "$d/control/kernel.elf" && { echo "AXV-TEST FAIL klog_followup.trigger_string_absent_in_control"; fail=1; } || echo "AXV-TEST PASS klog_followup.trigger_string_absent_in_control"
  grep -aqF "klog panic test trigger" "$d/default/kernel.elf" && { echo "AXV-TEST FAIL klog_followup.trigger_string_absent_in_default"; fail=1; } || echo "AXV-TEST PASS klog_followup.trigger_string_absent_in_default"
else
  echo "AXV-TEST FAIL klog_followup.kernel_elfs_missing"; fail=1
fi
exit $fail
