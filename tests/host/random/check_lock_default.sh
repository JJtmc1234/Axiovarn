#!/bin/sh
# SPDX-License-Identifier: MIT
# Compile-only (preprocessor) check of the RNG_LOCK default selection in ax/random.h.
# Never builds or runs a freestanding object (ax_sched_irq_save executes cli). Host-tested only.
# AX_RANDOM_INC overrides the include dir (default kernel/include). Exit 0 pass, 77 skip, else fail.
cd "$(dirname "$0")/../../.." || exit 2
INC=${AX_RANDOM_INC:-kernel/include}
CC=${CC:-clang}
if [ ! -f "$INC/ax/random_lock.h" ] || ! command -v "$CC" >/dev/null 2>&1; then
  echo "SKIP: $INC/ax/random_lock.h or $CC not available (random.h without the kernel lock default)"
  exit 77
fi
ulimit -c 0 2>/dev/null
BASE=${AX_TMP:-$HOME/.cache/axiovarn/rng-tests}
mkdir -p "$BASE" || exit 2
T=$(mktemp -d "$BASE/lockdef.XXXXXX") || exit 2
trap 'rm -rf "$T"' EXIT
printf '#include <ax/random.h>\nMARK_LOCK RNG_LOCK(flg)\nMARK_UNLOCK RNG_UNLOCK(flg)\n' >"$T/t.c"
fail=0
# expand: name, expected LOCK, expected UNLOCK, compiler flags...
expand() {
  name=$1; wl=$2; wu=$3; shift 3
  out=$($CC -E -P -I"$INC" "$@" "$T/t.c" 2>&1) || { echo "FAIL $name: preprocess error"; echo "$out" | sed 's/^/    /'; fail=1; return; }
  gl=$(echo "$out" | sed -n 's/^MARK_LOCK *//p' | sed 's/  */ /g')
  gu=$(echo "$out" | sed -n 's/^MARK_UNLOCK *//p' | sed 's/  */ /g')
  if [ "$gl" = "$wl" ] && [ "$gu" = "$wu" ]; then echo "PASS $name"
  else echo "FAIL $name"; echo "    LOCK   got: $gl"; echo "           want: $wl"
       echo "    UNLOCK got: $gu"; echo "           want: $wu"; fail=1; fi
}
NOOP_L='((void)((flg) = 0))'; NOOP_U='((void)(flg))'
KERN_L='((flg) = ax_sched_irq_save())'; KERN_U='ax_sched_irq_restore(flg)'
expand "hosted: no-op default"                 "$NOOP_L" "$NOOP_U"
expand "hosted: own RNG_LOCK wins"             "MYLOCK(flg)" "MYUNLOCK(flg)" '-DRNG_LOCK(f)=MYLOCK(f)' '-DRNG_UNLOCK(f)=MYUNLOCK(f)'
expand "hosted + AX_HOST_TEST: no-op"          "$NOOP_L" "$NOOP_U" -DAX_HOST_TEST
expand "freestanding: irq save/restore"        "$KERN_L" "$KERN_U" -ffreestanding
expand "freestanding + AX_HOST_TEST: no-op"    "$NOOP_L" "$NOOP_U" -ffreestanding -DAX_HOST_TEST
expand "freestanding: own RNG_LOCK wins"       "MYLOCK(flg)" "MYUNLOCK(flg)" -ffreestanding '-DRNG_LOCK(f)=MYLOCK(f)' '-DRNG_UNLOCK(f)=MYUNLOCK(f)'
exit $fail
