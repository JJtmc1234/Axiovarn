#!/bin/sh
# SPDX-License-Identifier: MIT
# Mutation proof for tests/host/qemu_runners/run.sh: for each of the 15 die sites (3 runners x 5) remove the die
# and show the suite FAILS by name. Not a run-all entry (it edits tests/qemu/*.sh in place and restores them).
# Usage: AX_CACHE=<dir under ~/.cache/axiovarn> sh tests/host/qemu_runners/mutate.sh [stale]
#   stale: also pre-create the OLD stale names (relative-leaf, relative) in the repo root and mutate the absolute check:
#          the absolute-build case must still FAIL (a stale directory must not yield a vacuous pass).
set -u
cd "$(dirname "$0")/../../.." || exit 2
ROOT=$(pwd -P)
T=$(mktemp -d "${AX_CACHE:?set AX_CACHE to a dir under ~/.cache/axiovarn}/mutate.XXXXXX") || exit 2
for x in sched sched-user sched-boot; do cp "tests/qemu/$x.sh" "$T/$x.orig"; done
restore() { for x in sched sched-user sched-boot; do cp "$T/$x.orig" "tests/qemu/$x.sh"; done; }   # own loop var: callers loop over r
trap 'restore; rm -rf -- "$T"' EXIT INT TERM
N=0
mut() {   # mut <runner> <site> <sed expression>   (own variable names: the caller loops over r)
	mr=$1; site=$2; ex=$3; N=$((N+1))
	restore
	sed -i "$ex" "tests/qemu/$mr.sh"
	if cmp -s "tests/qemu/$mr.sh" "$T/$mr.orig"; then echo "MUTATION $mr.$site: NOT APPLIED (sed matched nothing)"; return; fi
	mkdir -p "$T/run$N"    # fresh AX_TMP per mutation: a dir created by one mutated runner must not leak into the next
	out=$(AX_TMP="$T/run$N" sh tests/host/qemu_runners/run.sh 2>&1); rc=$?
	got=$(echo "$out" | grep "AXV-TEST FAIL" | sed 's/ (rc=.*//; s/AXV-TEST FAIL //' | tr '\n' ' ')
	if [ "$rc" != 0 ] && echo "$got" | grep -q "qemu_runners.$mr.$site"; then echo "MUTATION $mr.$site: CAUGHT by $got"
	else echo "MUTATION $mr.$site: SURVIVED (rc=$rc, failures: ${got:-none})"; fi
}
if [ "${1:-}" = stale ]; then
	# never delete a directory we did not create: refuse if the stale names already exist
	[ ! -e "$ROOT/relative-leaf" ] && [ ! -e "$ROOT/relative" ] || { echo "refusing: ./relative-leaf or ./relative already exists in $ROOT (not ours)"; exit 2; }
	mkdir -p "$ROOT/relative-leaf" "$ROOT/relative/path"       # the old stale names (created by us, removed by us)
	trap 'restore; rm -rf -- "$T" "$ROOT/relative-leaf" "$ROOT/relative"' EXIT INT TERM
	mut sched-boot absolute-build '/BUILD must be an absolute path/d'
	exit 0
fi
for r in sched sched-user sched-boot; do
	mut $r absolute-build '/BUILD must be an absolute path/d'
	mut $r build-parent   '/parent of BUILD does not exist/d'
	mut $r absolute-build-multi 's#in /\*) ;; \*) die#in /*) ;; */*) ;; *) die#'      # only single-component relative names rejected
	mut $r build-parent-is-file 's#-d "\$(dirname "\$BUILD")"#-e "$(dirname "$BUILD")"#'      # a regular file accepted as the parent
	mut $r mkdir          's/ || die "cannot create build dir \$B"//'
	mut $r make-fails     's/ || die "kernel build failed"/ || true/'
	mut $r mkiso-fails    's/die "scripts\/mkiso.sh failed (log: \$B\/mkiso.log)"/true/'
done
