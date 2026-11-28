#!/bin/sh
# SPDX-License-Identifier: MIT
# tests/host/run-all.sh entry for kernel/sched/sched_boot.c (T008, L05-W08). Fake arch (ax_usermode_init and
# ax_sched_arch_bind are stubs that record calls). HOST test only. Writes only under $AX_TMP. exit 0/77.
set -u
cd "$(dirname "$0")/../../.." || exit 2
: "${AX_TMP:?run.sh must be started by tests/host/run-all.sh (AX_TMP unset)}"
CC=${CC:-cc}
command -v "$CC" >/dev/null 2>&1 || { echo "$CC not installed"; exit 77; }
INC="-Ikernel/include -Itests/host/sched/stub-include"
F="-std=gnu11 -Wall -Wextra -Werror -O1 -g -DAX_HOST_TEST $INC"
"$CC" $F -mgeneral-regs-only -fno-pie -c kernel/sched/sched.c -o "$AX_TMP/sched.o" || exit 1
"$CC" $F -mgeneral-regs-only -fno-pie -c kernel/sched/switch.c -o "$AX_TMP/switch.o" || exit 1
# default build: sched_boot.c must define nothing
"$CC" $F -fno-pie -c kernel/sched/sched_boot.c -o "$AX_TMP/boot_off.o" || exit 1
if nm "$AX_TMP/boot_off.o" | grep -q ax_sched_boot; then echo "AXV-TEST FAIL sched_boot.default-build-empty"; exit 1; fi
echo "AXV-TEST PASS sched_boot.default-build-empty"
for neg in "" -DAX_SCHED_TEST_BOOT_NO_USERMODE_INIT; do
  "$CC" $F -DAX_SCHED_BOOT $neg -fno-pie -c kernel/sched/sched_boot.c -o "$AX_TMP/boot_on.o" || exit 1
  "$CC" $F -DAX_SCHED_BOOT -fno-pie -no-pie "$AX_TMP/sched.o" "$AX_TMP/switch.o" "$AX_TMP/boot_on.o" tests/host/sched/arch_fpu_host.c \
     tests/host/sched/alloc_stub.c tests/host/sched_boot/test_boot.c -o "$AX_TMP/test_boot" || exit 1
  if [ -z "$neg" ]; then "$AX_TMP/test_boot" || exit 1
  else
    if "$AX_TMP/test_boot" >"$AX_TMP/neg.out" 2>&1; then echo "AXV-TEST FAIL sched_boot.negative-not-detected"; exit 1; fi
    echo "AXV-TEST PASS sched_boot.negative-no-usermode-init-detected"
  fi
done

# The QEMU runners must fail LOUDLY (rc 70, message, no QEMU run) on a bad BUILD: a silent death could turn a
# failed negative control into a missing result.
for r in sched-boot sched-user; do
  A=$(cd "$AX_TMP" && pwd -P); : > "$A/afile"
  for bad in "relative-leaf" "relative/path" "$A/no-such-parent/dir" "$A/afile/sub" "$A/afile"; do
    out=$(BUILD="$bad" sh "tests/qemu/$r.sh" 2>&1); rc=$?
    if [ "$rc" = 70 ] && echo "$out" | grep -q "$r.sh: error:"; then echo "AXV-TEST PASS sched_boot.runner-$r-bad-build-rc70 ($bad)"
    else echo "AXV-TEST FAIL sched_boot.runner-$r-bad-build-rc70 ($bad): rc=$rc"; exit 1; fi
  done
done
