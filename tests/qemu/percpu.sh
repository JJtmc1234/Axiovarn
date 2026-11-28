#!/bin/sh
# SPDX-License-Identifier: MIT
# QEMU test: ax_percpu_installed() is 0 before ax_percpu_install and 1 after; ax_percpu()/ax_cpu_index() read the block through GS.
# pass = rc 33 and no FAIL. --double-install: a second ax_percpu_install must panic ("called twice"), rc != 33. Scratch: mktemp under $AX_TMP or ~/.cache/axiovarn, removed on exit. Add --no-kvm for TCG.
set -eu
cd "$(dirname "$0")/../.."
kvm=""; DEFS="-DAX_PERCPU_QTEST"; dbl=0
for a in "$@"; do case $a in --no-kvm) kvm=--no-kvm;; --double-install) DEFS="$DEFS -DAX_PERCPU_QTEST_DOUBLE"; dbl=1;; esac; done
ROOT=${AX_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$ROOT"
B=$(mktemp -d "$ROOT/percpu.XXXXXX")
trap 'rm -rf "$B"' EXIT; trap 'exit 130' INT; trap 'exit 143' TERM
make -s -B -f kernel/Makefile.inc BUILD="$B" CFLAGS="$DEFS" LDFLAGS="--wrap=kmain" "$B/kernel.elf"
KERNEL="$B/kernel.elf" OUT="$B/axiovarn.iso" BUILD="$B" scripts/mkiso.sh >"$B/mkiso.log" 2>&1 || { cat "$B/mkiso.log"; exit 1; }
rc=0
TMPDIR="$B" ISO="$B/axiovarn.iso" BUILD="$B" timeout ${QEMU_TIMEOUT:-40} scripts/run-qemu.sh --headless $kvm --serial-file "$B/serial.log" 2>/dev/null || rc=$?
sed 's/\x1b\[[0-9;?=]*[a-zA-Z]//g' "$B/serial.log" | grep -a -E 'AXV-TEST|PANIC|EXCEPTION' || true
echo "qemu exit code: $rc (33 = pass, 35 = fail)"
if [ "$dbl" = 1 ]; then   # negative control: the second install must panic
  grep -aq "called twice on this CPU" "$B/serial.log" && [ "$rc" != 33 ] && ! grep -aq 'AXV-TEST END percpu' "$B/serial.log" && echo "NEGATIVE CONTROL OK (second install panicked)"
else
  [ "$rc" = 33 ] && ! grep -aq 'AXV-TEST FAIL' "$B/serial.log"
fi
