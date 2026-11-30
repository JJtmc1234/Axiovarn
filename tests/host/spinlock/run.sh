#!/bin/sh
# SPDX-License-Identifier: MIT
# Host tests for ax/spinlock.h (T034). Contract: exit 0 pass, 77 skip, 1 fail; 120 s budget;
# scratch only under $AX_TMP (default ~/.cache/axiovarn/spinlock-host), in a private mktemp dir.
# Honors CC. Sanitizers (ASan+UBSan, TSan) are used when the compiler supports them.
# Label: HOST-TESTED, not QEMU.
cd "$(dirname "$0")/../../.." || exit 2
ulimit -c 0
if [ -z "$AX_SPIN_INNER" ]; then
    AX_SPIN_INNER=1 exec timeout 120 sh "$0" "$@"
fi
CC=${CC:-clang}
command -v "$CC" >/dev/null 2>&1 || { echo "spinlock: no compiler ($CC), skip"; exit 77; }
BASE=${AX_TMP:-$HOME/.cache/axiovarn/spinlock-host}
mkdir -p "$BASE" || exit 2
T=$(mktemp -d "$BASE/spin.XXXXXX") || exit 2
trap 'rm -rf "$T"' EXIT
export ASAN_OPTIONS=abort_on_error=0:handle_abort=0:exitcode=1 UBSAN_OPTIONS=abort_on_error=0:halt_on_error=1:exitcode=1 TSAN_OPTIONS=exitcode=1
F="-std=gnu11 -g -Wall -Wextra -Werror -Ikernel/include -DAX_HOST_TEST"
SRC=tests/host/spinlock/test_spinlock.c
cat >"$T/p.c" <<'EOP'
#include <pthread.h>
int main(void){return 0;}
EOP
$CC "$T/p.c" -o "$T/p" -pthread 2>/dev/null || { echo "spinlock: no pthreads, skip"; exit 77; }
san=""; $CC -fsanitize=address,undefined "$T/p.c" -o "$T/pa" -pthread 2>/dev/null && "$T/pa" 2>/dev/null && san="address,undefined"
tsan=""; $CC -fsanitize=thread "$T/p.c" -o "$T/pt" -pthread 2>/dev/null && "$T/pt" 2>/dev/null && tsan=thread
# Load guard: the SMP stress is CPU hungry. Always run the binaries at nice 19; when loadavg > 30 also cap the
# thread count to min(4, 8, nproc/4), at least 2 (4 is the default, a cap never raises it).
NICE="nice -n 19"
TH=""
la=$(cut -d. -f1 /proc/loadavg 2>/dev/null); np=$(nproc 2>/dev/null || echo 4)
if [ "${la:-0}" -gt 30 ]; then
    n=$((np / 4)); [ "$n" -gt 8 ] && n=8; [ "$n" -gt 4 ] && n=4; [ "$n" -lt 2 ] && n=2
    TH="-DNTHREADS=$n"; echo "spinlock: loadavg $la > 30, using $n threads"
fi
fail=0; skipped=0
run() {  # name, sanitizer-list, extra flags...
    name=$1; sz=$2; shift 2
    sf=""; [ -n "$sz" ] && sf="-fsanitize=$sz -fno-sanitize-recover=all"
    # shellcheck disable=SC2086
    $CC $F $sf $TH "$@" "$SRC" -o "$T/$name" -pthread || { echo "spinlock: BUILD FAIL $name"; fail=1; return; }
    # shellcheck disable=SC2086
    $NICE "$T/$name"; rc=$?
    if [ $rc -eq 77 ]; then echo "spinlock: SKIP $name (inconclusive, not a pass)"; skipped=1
    elif [ $rc -ne 0 ]; then echo "spinlock: RUN FAIL $name"; fail=1; fi
}
run smp_O1 "" -O1 -DT_SMP -DAX_ARCH_ENABLE_SMP=1
run smp_O2 "" -O2 -DT_SMP -DAX_ARCH_ENABLE_SMP=1
run up_O1  "" -O1 -DT_UP  -DAX_ARCH_ENABLE_SMP=0
run up_O2  "" -O2 -DT_UP  -DAX_ARCH_ENABLE_SMP=0
if [ -n "$san" ]; then
    run smp_asan "$san" -O1 -DT_SMP -DAX_ARCH_ENABLE_SMP=1
    run up_asan  "$san" -O1 -DT_UP  -DAX_ARCH_ENABLE_SMP=0
fi
[ -n "$tsan" ] && run smp_tsan thread -O1 -DT_SMP -DAX_ARCH_ENABLE_SMP=1 -DITERS=20000
run dbg_smp "" -O1 -DT_DBG -DAX_SPIN_DEBUG -DAX_SPIN_LIMIT=2000 -DAX_ARCH_ENABLE_SMP=1
run dbg_up  "" -O1 -DT_DBG -DAX_SPIN_DEBUG -DAX_ARCH_ENABLE_SMP=0
[ -n "$tsan" ] && run smp_dbg_tsan thread -O1 -DT_SMP -DAX_SPIN_DEBUG -DAX_ARCH_ENABLE_SMP=1 -DITERS=20000   # the T_DBG deadlock-hook suite (longjmp) is NOT run under TSan: TSan cannot follow longjmp
# Negative control: lock compiled out; the forced interleaving loses an update in every trial, deterministically.
run neg "" -O1 -DT_NEG -DNO_LOCK -DAX_ARCH_ENABLE_SMP=1
# Freestanding compile of a TU that includes the header (kernel flags; SMP off, SMP on, SMP on + debug).
cat >"$T/fs.c" <<'EOP'
#include <ax/spinlock.h>
static struct ax_spinlock g = AX_SPINLOCK_INIT;
int fs_use(void)
{
    uint64_t f;
    ax_spin_lock_irqsave(&g, &f); ax_spin_assert_held(&g); ax_spin_unlock_irqrestore(&g, f);
    if (ax_spin_trylock_irqsave(&g, &f)) ax_spin_unlock_irqrestore(&g, f);
    ax_spin_lock(&g); ax_spin_unlock(&g);
    return ax_spin_trylock(&g);
}
EOP
for v in "0" "1" "1 -DAX_SPIN_DEBUG"; do
    # shellcheck disable=SC2086
    $CC --target=x86_64-unknown-none-elf -std=gnu11 -ffreestanding -fno-stack-protector -fno-pic -fno-pie -fno-builtin \
        -mno-red-zone -mno-sse -mno-mmx -mno-80387 -mcmodel=kernel -Wall -Wextra -Werror -O2 -Ikernel/include \
        -DAX_ARCH_ENABLE_SMP=$v -c "$T/fs.c" -o "$T/fs.o" || { echo "spinlock: freestanding compile FAIL smp=$v"; fail=1; }
done
[ $fail -eq 0 ] && [ $skipped -eq 1 ] && { echo "spinlock: no failures but a control was inconclusive: SKIP"; exit 77; }
[ $fail -eq 0 ] && echo "spinlock: all passed (asan/ubsan: ${san:-none}; tsan: ${tsan:-none})"
exit $fail
