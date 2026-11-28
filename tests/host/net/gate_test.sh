#!/bin/sh
# SPDX-License-Identifier: MIT
# gate_test.sh - the AX_NET_ENABLE gate of kernel/net/Makefile.inc (T033, S0, L10-W02). HOST-MODEL (make, no kernel build).
# S0 has no non-test .c under kernel/net, so a listing of the real tree would prove nothing. This test copies kernel/ from
# ROOT into a private dir, adds a probe kernel/net/gate_probe.c, and asks make which sources the kernel would build.
#   gate_test.sh [ROOT]     ROOT = tree to test (default: the repo). Prints AXV-TEST lines; exit 0 iff no FAIL.
# Writes only under $AX_TMP (or a private mktemp dir under ~/.cache/axiovarn, removed on exit).
set -u
ROOT=$(cd "${1:-$(dirname "$0")/../../..}" && pwd -P) || exit 2
if [ -n "${AX_TMP:-}" ]; then PARENT=$AX_TMP; else PARENT=$HOME/.cache/axiovarn; fi
mkdir -p "$PARENT" || exit 2
B=$(mktemp -d "$PARENT/net-gate.XXXXXX") || exit 2
trap 'rm -rf "$B"' EXIT INT TERM
command -v make >/dev/null 2>&1 || { echo "make not installed"; exit 77; }
cp -R "$ROOT/kernel" "$B/kernel" || exit 2
printf '/* gate probe */\nint gate_probe;\n' > "$B/kernel/net/gate_probe.c"
printf '.DEFAULT_GOAL := show\ninclude kernel/Makefile.inc\nshow: ; @echo "KSRC=$(KSRC)"\n' > "$B/show.mk"
fail=0
res() { if [ "$2" = ok ]; then echo "AXV-TEST PASS gate.$1"; else echo "AXV-TEST FAIL gate.$1"; fail=1; fi; }
ksrc() { ( cd "$B" && make -s -f show.mk KERNEL_DIR=kernel "$@" 2>&1 ); }
d=$(ksrc);                       echo "$d" | grep -q 'kernel/net/gate_probe.c' && r=bad || r=ok; res "default_excludes_net" $r
d=$(ksrc AX_NET_ENABLE=0);       echo "$d" | grep -q 'kernel/net/gate_probe.c' && r=bad || r=ok; res "enable_0_excludes_net" $r
d=$(ksrc AX_NET_ENABLE=2);       echo "$d" | grep -q 'kernel/net/gate_probe.c' && r=bad || r=ok; res "enable_2_excludes_net" $r
d=$(ksrc AX_NET_ENABLE=);        echo "$d" | grep -q 'kernel/net/gate_probe.c' && r=bad || r=ok; res "enable_empty_excludes_net" $r
# negative control: with the gate open the SAME listing must contain the probe, or the checks above could never fail
d=$(ksrc AX_NET_ENABLE=1);       echo "$d" | grep -q 'kernel/net/gate_probe.c' && r=ok || r=bad; res "neg_enable_1_includes_net" $r
# the rest of the kernel is untouched by the gate: the non-net listing is identical open and closed
a=$(ksrc | tr ' ' '\n' | grep -v 'kernel/net/' | sort | md5sum)
b=$(ksrc AX_NET_ENABLE=1 | tr ' ' '\n' | grep -v 'kernel/net/' | sort | md5sum)
[ "$a" = "$b" ] && r=ok || r=bad; res "gate_changes_only_net_sources" $r
# a command-line CFLAGS (as the QEMU ring-3 harness passes) must not drop the gate's flags: `override` in the fragment
c=$( cd "$B" && make -s -n -f show.mk KERNEL_DIR=kernel BUILD=bb AX_NET_ENABLE=1 CFLAGS="-DFROM_CMDLINE" bb/kobj/net/gate_probe.o 2>&1 )
case "$c" in *-DAX_NET_ENABLE=1*-DFROM_CMDLINE*|*-DFROM_CMDLINE*-DAX_NET_ENABLE=1*) r=ok ;; *) r=bad ;; esac
res "cmdline_cflags_keeps_gate_define" $r
case "$c" in *-Ikernel/fs/include*) r=ok ;; *) r=bad ;; esac; res "cmdline_cflags_keeps_fs_include" $r
echo "AXV-TEST PASS gate.done"
[ $fail = 0 ] && exit 0 || exit 1
