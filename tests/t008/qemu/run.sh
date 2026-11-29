#!/bin/sh
# SPDX-License-Identifier: MIT
# Build and boot the T008 in-kernel suites in QEMU/KVM (L05-W14). Usage:
#   tests/t008/qemu/run.sh KROOT EXEC_ROOT [SYS_ROOT]
# SYS_ROOT (optional) tree with kernel/syscall/{dispatch,usercopy,handlers}.c and its headers (W10): adds the dispatch_adv suite
# KROOT     checkout of a tree that boots (kernel/Makefile.inc, scripts/mkiso.sh, scripts/run-qemu.sh, boot/)
# EXEC_ROOT tree holding kernel/exec/elf.c and kernel/include/ax/elf.h (W13). May be KROOT itself (full tree): then KROOT's own
#           kernel/exec/elf.c is built by kernel/Makefile.inc and this script does not compile it a second time (same for the
#           SYS_ROOT syscall sources: a file KROOT already has is never added again, so no duplicate symbols)
# Everything is built under $KROOT/build/t008 (KROOT must be a scratch copy, e.g. under a private mktemp -d in ~/.cache/axiovarn,
# never /tmp). Pass = QEMU status 33, an END marker and no FAIL marker. QEMU runs under timeout and is reaped.
set -eu
KROOT=$(cd "$1" && pwd); EXEC_ROOT=$(cd "$2" && pwd); SYS_ROOT=""; [ $# -ge 3 ] && SYS_ROOT=$(cd "$3" && pwd)
HERE=$(cd "$(dirname "$0")" && pwd)
B=build/t008
cd "$KROOT"
mkdir -p "$B/obj"
CF="--target=x86_64-unknown-none-elf -std=gnu11 -ffreestanding -fno-stack-protector -fno-pic -fno-pie -fno-builtin -mno-red-zone -mno-sse -mno-mmx -mno-80387 -mcmodel=kernel -Wall -Wextra -O2 -g -DAX_QEMU -I$KROOT/kernel/include -I$EXEC_ROOT/kernel/include${SYS_ROOT:+ -I$SYS_ROOT/kernel/include -DT008_WITH_DISPATCH}"
OBJS=""
SRCS="$HERE/selftest_main.c $HERE/../host/test_elf_adv.c"
# add a unit source from ROOT only if KROOT does not already have the same file (kernel/Makefile.inc would build it too)
add_unit() { [ -e "$KROOT/$1" ] || SRCS="$SRCS $2/$1"; }
add_unit kernel/exec/elf.c "$EXEC_ROOT"
if [ -n "$SYS_ROOT" ]; then
  SRCS="$SRCS $HERE/../host/test_dispatch_adv.c"
  for f in dispatch usercopy handlers; do add_unit "kernel/syscall/$f.c" "$SYS_ROOT"; done
fi
for src in $SRCS; do
  o="$B/obj/$(basename "$src" .c).o"
  # shellcheck disable=SC2086  # CF is a flag list, splitting is intended
  clang $CF -c "$src" -o "$o"
  OBJS="$OBJS $KROOT/$o"
done
rm -f "$B/kernel.elf"
make -s -f kernel/Makefile.inc BUILD="$B" LDFLAGS="--wrap=kmain $OBJS" "$B/kernel.elf"
KERNEL="$B/kernel.elf" OUT="$B/axiovarn.iso" scripts/mkiso.sh >"$B/mkiso.log" 2>&1 || { tail -20 "$B/mkiso.log" >&2; echo "run.sh: mkiso failed (log: $B/mkiso.log)" >&2; exit 1; }
rc=0
ISO="$B/axiovarn.iso" timeout 120 scripts/run-qemu.sh --headless --serial-file "$B/serial.log" 2>/dev/null || rc=$?
sed 's/\x1b\[[0-9;?]*[a-zA-Z]//g' "$B/serial.log" | grep -a -E 'AXV-TEST (BEGIN|FAIL|SKIP|END)|^#' || true
grep -a -c 'AXV-TEST PASS' "$B/serial.log" | sed 's/^/PASS lines: /'
echo "qemu exit code: $rc (33 = pass)"
for suite in elf_adv ${SYS_ROOT:+dispatch_adv}; do
  grep -aq "AXV-TEST END $suite " "$B/serial.log" || { echo "AXV-TEST FAIL $suite.no-end-marker (guest died, reset or hung; rc=$rc)"; exit 1; }
done
[ "$rc" = 33 ] && ! grep -aq 'AXV-TEST FAIL' "$B/serial.log"
