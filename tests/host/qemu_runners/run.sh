#!/bin/sh
# SPDX-License-Identifier: MIT
# tests/host/run-all.sh entry: the QEMU runners (sched.sh, sched-user.sh, sched-boot.sh) must fail LOUDLY, never silently:
# rc 70 (harness error; 33 = pass and 35 = test failure are reserved) AND the specific message, for each of their 5 die
# sites: absolute-BUILD (single- and multi-component relative name), BUILD-parent (missing; and a regular file), mkdir, kernel build, mkiso: 7 per runner x 3 runners = 21 checks, each mutated in mutate.sh.
# No QEMU and no real build ever starts: AXV_MAKE / AXV_MKISO are replaced by shims in every case, so even a MUTATED runner
# (see mutate.sh) cannot run a real build. Writes only under $AX_TMP; the relative-BUILD case needs a relative path, which the
# runners resolve against the repo root, so it uses a unique name that must not exist beforehand and is removed afterwards.
set -u
cd "$(dirname "$0")/../../.." || exit 2
: "${AX_TMP:?run.sh must be started by tests/host/run-all.sh (AX_TMP unset)}"
ROOT=$(pwd -P)
A=$(cd "$AX_TMP" && pwd -P)
mkdir -p "$A/shim" "$A/cwd" || exit 2
printf '#!/bin/sh\necho "shim make failing" >&2\nexit 1\n' > "$A/shim/make-fail"
printf '#!/bin/sh\necho "shim mkiso failing" >&2\nexit 1\n' > "$A/shim/mkiso-fail"
printf '#!/bin/sh\nexit 0\n' > "$A/shim/make-ok"
chmod +x "$A/shim"/*
: > "$A/afile"
rel="axv-relbuild.$$"
fail=0
# run <runner> <site> <expected message> <BUILD> <AXV_MAKE shim> : rc must be 70 and the output must contain the message
run() {
	r=$1; site=$2; msg=$3; b=$4; mk=$5
	out=$(cd "$A/cwd" && BUILD="$b" AXV_MAKE="$mk" AXV_MKISO="$A/shim/mkiso-fail" sh "$ROOT/tests/qemu/$r.sh" 2>&1); rc=$?
	if [ "$rc" = 70 ] && echo "$out" | grep -qF "$r.sh: error: $msg"; then
		echo "AXV-TEST PASS qemu_runners.$r.$site"
	else
		echo "AXV-TEST FAIL qemu_runners.$r.$site (rc=$rc, wanted 70 + '$msg')"; fail=1
	fi
}
for r in sched sched-user sched-boot; do
	[ ! -e "$ROOT/$rel" ] || { echo "AXV-TEST FAIL qemu_runners.stale-dir ($ROOT/$rel exists before the test)"; exit 1; }
	run "$r" absolute-build "BUILD must be an absolute path" "$rel" "$A/shim/make-fail"
	run "$r" absolute-build-multi "BUILD must be an absolute path" "$rel/sub" "$A/shim/make-fail"      # multi-component relative name
	run "$r" build-parent   "parent of BUILD does not exist" "$A/no-such-parent-$r/dir" "$A/shim/make-fail"
	run "$r" build-parent-is-file "parent of BUILD does not exist" "$A/afile/sub" "$A/shim/make-fail"   # the parent exists but is a regular FILE
	run "$r" mkdir          "cannot create build dir" "$A/afile" "$A/shim/make-fail"
	run "$r" make-fails     "kernel build failed" "$A/b-$r-make" "$A/shim/make-fail"
	run "$r" mkiso-fails    "scripts/mkiso.sh failed" "$A/b-$r-mkiso" "$A/shim/make-ok"
	rm -rf -- "$ROOT/$rel"    # only exists if a mutated runner created it
done
# A caller-given BUILD dir must never be deleted: a failing run (make shim) leaves its sentinel file and the dir in place.
for r in sched sched-user sched-boot; do
	mkdir -p "$A/owned-$r"; : > "$A/owned-$r/SENTINEL"
	run "$r" owned-build-kept "kernel build failed" "$A/owned-$r" "$A/shim/make-fail"
	if [ -f "$A/owned-$r/SENTINEL" ]; then echo "AXV-TEST PASS qemu_runners.$r.caller-build-dir-survives"
	else echo "AXV-TEST FAIL qemu_runners.$r.caller-build-dir-survives (sentinel gone)"; fail=1; fi
done
exit $fail
