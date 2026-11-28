#!/bin/sh
# SPDX-License-Identifier: MIT
# test_store.sh: model store layout tests (T040, L13-W04). HOST-TESTED: runs on the host in mktemp
# roots only, never inside Axiovarn or QEMU. Run from anywhere: sh userspace/ai/tests/test_store.sh
set -u
here=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/aistore-test.XXXXXX") || exit 1
trap 'chmod -R u+rwx "$work" 2>/dev/null; rm -rf "$work"' EXIT
pass=0
fail=0
echo "HOST-TESTED aistore (host scratch roots, not run in Axiovarn)"

ok() { pass=$((pass + 1)); echo "PASS $1"; }
bad() { fail=$((fail + 1)); echo "FAIL $1"; }
check() { # name, command...
	name=$1
	shift
	if "$@" >/dev/null 2>&1; then ok "$name"; else bad "$name"; fi
}

cat >"$work/drv.c" <<'EOC'
#include <stdio.h>
#include <string.h>
#include "aistore.h"
int main(int argc, char **argv)
{
	if (argc != 3)
		return 99;
	if (!strcmp(argv[1], "init"))
		return ai_store_init(argv[2]);
	if (!strcmp(argv[1], "check"))
		return ai_store_check(argv[2]);
	return 99;
}
EOC
cc -std=c11 -Wall -Wextra -Werror -I"$here/include" "$work/drv.c" "$here/src/store.c" -o "$work/drv" || { echo "FAIL build"; exit 1; }
drv=$work/drv

listing() { (cd "$1" && find . -mindepth 1 | sort | while read -r p; do
	printf '%s %s %s\n' "$(stat -c %a "$p")" "$(stat -c %F "$p" | tr ' ' _)" "$p"; done); }

cat >"$work/expected" <<'EOF2'
755 directory ./ai
755 directory ./ai/backends
755 directory ./ai/cache
755 directory ./ai/control
755 directory ./ai/log
755 directory ./ai/models
755 directory ./ai/models/active
755 directory ./ai/models/local
755 directory ./ai/runtime
755 directory ./ai/state
750 directory ./ai/state/audit
750 directory ./ai/state/memory
755 directory ./ai/status
755 directory ./ai/tasks
755 directory ./etc
755 directory ./etc/ai
755 directory ./etc/ai/grants
755 directory ./etc/ai/policy.d
EOF2
# sort expected the same way as find | sort
sort -k3 "$work/expected" >"$work/expected.s"

umask 077 # prove init sets modes explicitly, not via umask
r=$work/r1; mkdir "$r"
"$drv" init "$r" 2>"$work/err"; rc=$?
[ $rc -eq 0 ] && ok "init returns 0" || bad "init returns 0 (rc=$rc)"
listing "$r" | sort -k3 >"$work/got"
if diff "$work/expected.s" "$work/got" >"$work/diff"; then ok "init creates the exact tree"; else bad "init creates the exact tree"; cat "$work/diff"; fi
[ "$(find "$r" -type f | wc -l)" -eq 0 ] && ok "no files created" || bad "no files created"
check "check passes on fresh tree" "$drv" check "$r"

before=$(find "$r" -mindepth 1 -printf '%p %m %i %T@\n' | sort)
"$drv" init "$r" 2>/dev/null; rc=$?
after=$(find "$r" -mindepth 1 -printf '%p %m %i %T@\n' | sort)
[ $rc -eq 0 ] && [ "$before" = "$after" ] && ok "second init changes nothing" || bad "second init changes nothing"

# tamper 1: deleted dir
r=$work/r2; mkdir "$r"; "$drv" init "$r" 2>/dev/null
rmdir "$r/ai/tasks"
"$drv" check "$r" 2>"$work/err"; rc=$?
[ $rc -ne 0 ] && grep -q "ai/tasks: missing" "$work/err" && ok "check detects deleted dir" || bad "check detects deleted dir"
"$drv" init "$r" 2>/dev/null && "$drv" check "$r" 2>/dev/null && ok "init repairs deleted dir" || bad "init repairs deleted dir"

# tamper 2: wrong mode
r=$work/r3; mkdir "$r"; "$drv" init "$r" 2>/dev/null
chmod 777 "$r/ai/state/memory"
"$drv" check "$r" 2>"$work/err"; rc=$?
[ $rc -ne 0 ] && grep -q "ai/state/memory: wrong mode 0777, expected 0750" "$work/err" && ok "check detects wrong mode" || bad "check detects wrong mode"
"$drv" init "$r" 2>/dev/null; rc=$?
[ $rc -ne 0 ] && [ "$(stat -c %a "$r/ai/state/memory")" = 777 ] && ok "init reports but does not change existing wrong mode" || bad "init reports but does not change existing wrong mode"

# tamper 3: file where a dir should be
r=$work/r4; mkdir "$r"; "$drv" init "$r" 2>/dev/null
rmdir "$r/ai/cache"; : >"$r/ai/cache"
"$drv" check "$r" 2>"$work/err"; rc=$?
[ $rc -ne 0 ] && grep -q "ai/cache: not a directory" "$work/err" && ok "check detects file in place of dir" || bad "check detects file in place of dir"

# symlink where a dir should be, pointing outside the root
r=$work/r5; mkdir "$r" "$work/outside"; "$drv" init "$r" 2>/dev/null
rmdir "$r/ai/log"; ln -s "$work/outside" "$r/ai/log"
"$drv" check "$r" 2>"$work/err"; rc=$?
[ $rc -ne 0 ] && grep -q "ai/log: is a symlink" "$work/err" && ok "check detects symlink" || bad "check detects symlink"
"$drv" init "$r" 2>/dev/null
[ -z "$(ls -A "$work/outside")" ] && ok "nothing created through symlink outside root" || bad "nothing created through symlink outside root"

# symlinked parent must not be followed on init
r=$work/r6; mkdir "$r" "$work/outside2"; ln -s "$work/outside2" "$r/ai"
"$drv" init "$r" 2>"$work/err"; rc=$?
[ $rc -ne 0 ] && [ -z "$(ls -A "$work/outside2")" ] && ok "init does not follow symlinked ai dir" || bad "init does not follow symlinked ai dir"

# bad roots
"$drv" init "" 2>"$work/err"; rc=$?
[ $rc -ne 0 ] && grep -q "empty root" "$work/err" && ok "empty root refused (init)" || bad "empty root refused (init)"
"$drv" check "" 2>/dev/null && bad "empty root refused (check)" || ok "empty root refused (check)"
"$drv" init "$work/nonexistent" 2>/dev/null && bad "missing root refused" || ok "missing root refused"
[ ! -e "$work/nonexistent" ] && ok "missing root not created" || bad "missing root not created"
: >"$work/afile"
"$drv" init "$work/afile" 2>/dev/null && bad "file as root refused" || ok "file as root refused"

# pre-existing etc with its own mode is left alone
r=$work/r7; mkdir "$r" "$r/etc"; chmod 700 "$r/etc"
"$drv" init "$r" 2>/dev/null; rc=$?
[ $rc -eq 0 ] && [ "$(stat -c %a "$r/etc")" = 700 ] && ok "existing etc mode untouched" || bad "existing etc mode untouched"

echo "END aistore pass=$pass fail=$fail (HOST-TESTED)"
[ "$fail" -eq 0 ]
