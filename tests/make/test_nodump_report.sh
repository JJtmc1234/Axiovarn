#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Tests tests/host/nodump_report.sh against a fixture tree (AX_NODUMP_ROOT). Nothing is compiled or run;
# scratch is private (lib.sh), never /tmp.
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
. "$here/lib.sh"; ax_mktemp_into T nodumprep
ROOT=$AX_ROOT
P=0; F=0
ok()  { P=$((P+1)); echo "  ok   - $1"; }
bad() { F=$((F+1)); echo "  FAIL - $1"; [ -n "${2:-}" ] && printf '%s\n' "$2" | sed 's/^/         | /'; }
mk() { mkdir -p "$T/tests/host/$1"; printf '%s\n' "$3" > "$T/tests/host/$1/$2"; }
# shell-only runner: "make" only in a comment, a shim name, a printf and a mutation pattern
mk shellonly run.sh '#!/bin/sh
# a failing run (make shim) leaves the dir in place
printf "#!/bin/sh\nexit 1\n" > shim/make-fail
run absolute-build "x" "$A/shim/make-fail"
mut r make-fails "s/ || die/ || true/"'
# real builder: make behind timeout, no marker
mk builds run.sh '#!/bin/sh
timeout 110 make -s -C tests/x check'
mk builds t.c 'int main(void){return 0;}'
# compiles with $CC at the start of a line
mk ccline run.sh '#!/bin/sh
$CC -o t t.c'
# freestanding: covered by the -include header marker
mk freestanding run.sh '#!/bin/sh
make -s -f Makefile.inc CFLAGS="-include tests/common/nodump_start.h" init-hosttest'
# covered by the shared object
mk linked run.sh '#!/bin/sh
cc -o t t.c "$AX_NODUMP_OBJ"'
out=$(AX_NODUMP_ROOT=$T sh "$ROOT/tests/host/nodump_report.sh" 2>&1); rc=$?
[ "$rc" -eq 0 ] && ok "exit 0" || bad "exit $rc" "$out"
has() { printf '%s\n' "$out" | grep -Eq "$2" && ok "$1" || bad "$1" "$out"; }
has "shell-only runner is n/a, not MISSING" '^n/a +tests/host/shellonly '
has "make behind timeout is MISSING"        '^MISSING tests/host/builds '
has "\$CC at line start is MISSING"         '^MISSING tests/host/ccline '
printf '%s\n' "$out" | grep -q 'tests/host/freestanding' && bad "freestanding dir must not be listed" "$out" || ok "nodump_start.h marker counts as covered (not listed)"
printf '%s\n' "$out" | grep -q 'tests/host/linked' && bad "linked dir must not be listed" "$out" || ok "AX_NODUMP_OBJ counts as covered (not listed)"
has "summary counts 2 of 6 (fixture dirs plus tests/host)" 'nodump report: 2 of 6 '
# real tree: the two known false positives stay fixed
real=$(sh "$ROOT/tests/host/nodump_report.sh" 2>&1)
printf '%s\n' "$real" | grep -q '^MISSING tests/host/qemu_runners' && bad "qemu_runners wrongly MISSING" || ok "real tree: qemu_runners not MISSING"
echo "passed $P, failed $F"
[ "$F" -eq 0 ]
