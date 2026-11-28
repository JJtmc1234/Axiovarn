#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Host test of the log judge in tests/boot/random.sh. No QEMU. Evidence label: host-tested.
set -u
ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
mkdir -p "$HOME/.cache/axiovarn/rng-tests"
T=$(mktemp -d -p "$HOME/.cache/axiovarn/rng-tests")
trap 'rm -rf "$T"' EXIT
pass=0 fail=0
case_() { # name expected_rc log-content
  printf '%b' "$3" > "$T/l"; "$ROOT/tests/boot/random.sh" --check "$T/l" >/dev/null 2>&1; rc=$?
  if [ "$rc" = "$2" ]; then pass=$((pass+1)); echo "AXV-TEST PASS randomjudge.$1"; else fail=$((fail+1)); echo "AXV-TEST FAIL randomjudge.$1 rc=$rc want=$2"; fi
}
echo "AXV-TEST BEGIN randomjudge"
case_ seeded_hw_ok 0 'Axiovarn kernel booted\nrandom: seed_state=seeded sources=0x300\n'
case_ seeded_rdrand_only 0 'Axiovarn kernel booted\nrandom: seed_state=seeded sources=0x100\n'
case_ weak_no_hw 0 'Axiovarn kernel booted\nrandom: seed_state=weak sources=0x0\n'
case_ unseeded_no_hw 0 'Axiovarn kernel booted\nrandom: seed_state=unseeded sources=0x0\n'
case_ weak_jitter_only 0 'Axiovarn kernel booted\nrandom: seed_state=weak sources=0x400\n'
case_ seeded_jitter_only 1 'Axiovarn kernel booted\nrandom: seed_state=seeded sources=0x400\n'
case_ seeded_all_three 0 'Axiovarn kernel booted\nrandom: seed_state=seeded sources=0x700\n'
case_ seeded_kvm_jitter_failed 0 'Axiovarn kernel booted\nrandom: seed_state=seeded sources=0x300\n'
case_ seeded_but_no_hw 1 'Axiovarn kernel booted\nrandom: seed_state=seeded sources=0x0\n'
case_ weak_but_hw_worked 1 'Axiovarn kernel booted\nrandom: seed_state=weak sources=0x300\n'
case_ no_seed_line 1 'Axiovarn kernel booted\n'
case_ two_lines 1 'Axiovarn kernel booted\nrandom: seed_state=weak sources=0x0\nrandom: seed_state=weak sources=0x0\n'
case_ bad_word 1 'Axiovarn kernel booted\nrandom: seed_state=great sources=0x0\n'
case_ bad_sources 1 'Axiovarn kernel booted\nrandom: seed_state=weak sources=3\n'
case_ before_banner 1 'random: seed_state=weak sources=0x0\nAxiovarn kernel booted\n'
case_ no_banner 1 'random: seed_state=weak sources=0x0\n'
case_ test_fail 1 'Axiovarn kernel booted\nrandom: seed_state=weak sources=0x0\nAXV-TEST FAIL boot.x check_false\n'
case_ panic 1 'Axiovarn kernel booted\nrandom: seed_state=weak sources=0x0\nkernel panic\n'
case_ suite_noend 1 'Axiovarn kernel booted\nrandom: seed_state=weak sources=0x0\nAXV-TEST BEGIN random\n'
case_ suite_ok 0 'Axiovarn kernel booted\nrandom: seed_state=weak sources=0x0\nAXV-TEST BEGIN random\nAXV-TEST END random pass=3 fail=0 skip=0\n'
echo "AXV-TEST END randomjudge pass=$pass fail=$fail skip=0"
[ "$fail" = 0 ]
