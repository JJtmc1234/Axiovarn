#!/bin/sh
# SPDX-License-Identifier: MIT
# mutations.sh - mutation check for the S0 socket-layer tests (T033, L10-W02). HOST-MODEL.
# Each mutant breaks ONE rule in a PRIVATE COPY of the files (the source tree is never written: tests/host/run-all.sh forbids
# it, and a trap-restore could destroy uncommitted edits). build_and_run.sh must then FAIL BY A CHECK:
#   rc 1, an "AXV-TEST FAIL" line naming the check, no timeout, no sanitizer / UBSan runtime error, no "AXV-BUILD ERROR".
# A mutant that survives, hangs, crashes or dies by sanitizer is reported BAD and the script exits 1. A pattern that does not
# match exactly once is BROKEN (also exit 1). Scratch: a private mktemp dir under $AX_TMP or ~/.cache/axiovarn.
#   tests/host/net/mutations.sh [N]        all mutants, or only mutant N
# Mutant rows (below): num ~ name ~ file ~ old ~ new   (\n and \t are escapes, \& a literal &, separator is a tilde).
set -u
ROOT=$(cd "$(dirname "$0")/../../.." && pwd -P) || exit 2
command -v python3 >/dev/null 2>&1 || { echo "python3 not installed"; exit 77; }
ulimit -c 0
if [ -n "${AX_TMP:-}" ]; then PARENT=$AX_TMP; else PARENT=$HOME/.cache/axiovarn; fi
mkdir -p "$PARENT" || exit 2
P=$(mktemp -d "$PARENT/net-mut.XXXXXX") || exit 2
trap 'rm -rf "$P"' EXIT INT TERM
MAX_SECS=${MAX_SECS:-90}
only=${1:-}
MUT='1~gate never opens (AX_NET_ENABLE=1 ignored)~kernel/net/Makefile.inc~ifneq ($(AX_NET_ENABLE),1)~ifneq (x,y)
2~gate always open (net sources always built)~kernel/net/Makefile.inc~ifneq ($(AX_NET_ENABLE),1)~ifneq (1,1)
3~command-line CFLAGS can drop the gate flags (override removed)~kernel/net/Makefile.inc~obj/net/%.o: override CFLAGS~obj/net/%.o: CFLAGS
4~compat: AX_SO_PEERCRED wrong~kernel/net/ax_net_compat.h~#define AX_SO_PEERCRED 17~#define AX_SO_PEERCRED 18
5~compat: real-ABI sentinel disabled (structs defined twice)~kernel/net/ax_net_compat.h~#ifdef AX_AF_UNIX\n#define AX_NET_COMPAT_REAL_ABI 1~#if 0\n#define AX_NET_COMPAT_REAL_ABI 1
6~compat: msg_namelen unsigned~kernel/net/ax_net_compat.h~\tint32_t msg_namelen;~\tuint32_t msg_namelen;
7~compat: gate #error removed~kernel/net/ax_net_compat.h~#error "kernel/net/ax_net_compat.h is inside the AX_NET_ENABLE gate: build with AX_NET_ENABLE=1 (kernel) or -DAX_HOST_TEST (host tests)"~#warning "gate removed"
8~compat: SOCK_TYPE_MASK wrong~kernel/net/ax_net_compat.h~#define AX_SOCK_TYPE_MASK 0xf~#define AX_SOCK_TYPE_MASK 0x7
9~lock: restore skipped (host model)~kernel/net/ax_net_lock.h~\tax_net_host_irq_enabled = (int)flags;~\t(void)flags;
10~lock: restore always enables~kernel/net/ax_net_lock.h~\tax_net_host_irq_enabled = (int)flags;~\tax_net_host_irq_enabled = 1; (void)flags;
11~lock: kernel path does not cli~kernel/net/ax_net_lock.h~popq %0; cli~popq %0; nop
12~lock: kernel path never restores RFLAGS~kernel/net/ax_net_lock.h~pushq %0; popfq~nop
13~limits: per-process cap above the global cap~kernel/net/ax_net_limits.h~#define AX_NET_INFLIGHT_PER_PROC   256 ~#define AX_NET_INFLIGHT_PER_PROC   9000
14~limits: SCM_MAX_FD above the fd table~kernel/net/ax_net_limits.h~#define AX_SCM_MAX_FD              253 ~#define AX_SCM_MAX_FD              300
15~harness: nocore constructor not included~tests/host/net/net_host.h~#include "../nocore.h"~
16~harness: fault switch never faults~tests/host/net/net_host.c~return fault_at \&\& copies >= fault_at ? -AX_EFAULT : 0;~return 0;
17~harness: hook nonzero ignored~tests/host/net/net_host.c~if (!wait_hook || wait_hook(chan) != 0) return -AX_EINTR;~if (!wait_hook) return -AX_EINTR; wait_hook(chan);
18~harness: alloc failure injection off~tests/host/net/net_host.c~if (alloc_fail_at > 0 \&\& alloc_calls == alloc_fail_at) return NULL;~if (alloc_fail_at > 0 \&\& alloc_calls == alloc_fail_at) { }
19~harness: ax_time_now not constant~tests/host/net/net_host.c~uint64_t ax_time_now(void) { return NET_HOST_NOW; }~uint64_t ax_time_now(void) { return NET_HOST_NOW + (uint64_t)waits; }
20~fdtable: fill ignores the target count~tests/host/net/net_host_fd.c~for (int i = 0; i < AX_FD_MAX \&\& used < n; i++) {~for (int i = 0; i < AX_FD_MAX \&\& used < n + 1; i++) {
21~fdtable: owner not set~tests/host/net/net_host_fd.c~if (t) ax_fdtable_set_owner(t, owner);~(void)owner;
22~run.sh: a failing slice is ignored~tests/host/net/run.sh~[ "$nfail" -gt 0 ] \&\& exit 1~[ 1 -eq 0 ] \&\& exit 1
23~run.sh: lexical instead of natural order~tests/host/net/run.sh~sort -V~sort
24~run.sh: slice glob matches nothing~tests/host/net/run.sh~_build\.sh$~_buildXsh$
25~run.sh: all-skip no longer 77~tests/host/net/run.sh~[ "$npass" -eq 0 ] \&\& exit 77~[ 1 -eq 0 ] \&\& exit 77
26~run.sh: timeout not enforced~tests/host/net/run.sh~timeout "$SLICE_TIMEOUT" sh "$1"~sh "$1"'
n=0; bad=0
# baseline sanity: the UNMUTATED copy must pass, otherwise every mutant would be "caught" by an unrelated failure
mkdir -p "$P/base/tests/host" && cp -R "$ROOT/kernel" "$P/base/kernel" && cp -R "$ROOT/tests/host/net" "$P/base/tests/host/net" && cp "$ROOT/tests/host/nocore.h" "$P/base/tests/host/nocore.h" || exit 2
if ! AX_TMP="$P" sh "$P/base/tests/host/net/build_and_run.sh" "$P/base" >"$P/base.out" 2>&1; then
	echo "BASELINE FAILS: fix the tests first"; grep -m5 'FAIL\|ERROR' "$P/base.out"; exit 1
fi
echo "$MUT" > "$P/rows"
while IFS='~' read -r num name file old new; do
	[ -n "$only" ] && [ "$only" != "$num" ] && continue
	n=$((n + 1))
	W="$P/m$num"; mkdir -p "$W/tests/host" || exit 2
	cp -R "$ROOT/kernel" "$W/kernel" && cp -R "$ROOT/tests/host/net" "$W/tests/host/net" && cp "$ROOT/tests/host/nocore.h" "$W/tests/host/nocore.h" || exit 2
	if ! python3 -I - "$W/$file" "$old" "$new" <<'PY'
import sys
f, old, new = sys.argv[1:4]
un = lambda s: s.replace('\\n', '\n').replace('\\t', '\t').replace('\\&', '&')
old, new = un(old), un(new)
s = open(f).read()
if s.count(old) != 1:
    print("pattern matches %d times" % s.count(old)); sys.exit(1)
open(f, 'w').write(s.replace(old, new))
PY
	then echo "BROKEN  #$num $name (pattern did not match exactly once)"; bad=$((bad + 1)); continue; fi
	t0=$(date +%s)
	AX_TMP="$P" sh "$W/tests/host/net/build_and_run.sh" "$W" >"$P/out$num" 2>&1; rc=$?
	secs=$(( $(date +%s) - t0 ))
	if [ $rc = 1 ] && grep -q '^AXV-TEST FAIL' "$P/out$num" && ! grep -q 'AXV-BUILD ERROR\|runtime error\|AddressSanitizer\|FAIL run\.timeout' "$P/out$num" && [ $secs -lt $MAX_SECS ]; then
		echo "CAUGHT  #$num $name ($(grep -m1 '^AXV-TEST FAIL' "$P/out$num"))"
	else
		echo "BAD     #$num $name rc=$rc secs=$secs"; grep -m3 'FAIL\|ERROR' "$P/out$num" | sed 's/^/        /'; bad=$((bad + 1))
	fi
done < "$P/rows"
echo "mutations: $n run, $bad bad"
[ $bad = 0 ] && exit 0 || exit 1
