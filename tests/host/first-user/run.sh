#!/bin/sh
# SPDX-License-Identifier: MIT
# Host test for kernel/exec/first_user.c with fakes (see test_first_user.c). run-all contract: 0 pass, 77 skip, else fail.
# Includes a mutation control: first_user.c with the aspace_destroy calls removed must make the test FAIL.
set -eu
here=$(cd "$(dirname "$0")" && pwd); root=$(cd "$here/../../.." && pwd)
command -v gcc >/dev/null 2>&1 || { echo "skip: gcc not found"; exit 77; }
base=${AX_TMP:-${AX_CACHE:-$HOME/.cache/axiovarn}/host-first-user}
case $base in /tmp/*) echo "run.sh: refusing /tmp" >&2; exit 2;; esac
mkdir -p "$base"; out=$(mktemp -d "$base/fu.XXXXXX")
trap 'rm -rf "${out:?}"' EXIT; trap 'exit 130' INT; trap 'exit 143' TERM
cc="gcc -std=gnu11 -Wall -Wextra -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -DAX_FIRST_USER_BOOT -DAX_SCHED_BOOT -DAX_EXEC_ENABLE -DAX_HOST_TEST -I$here/include -I$root/kernel/include"
$cc -o "$out/t" "$here/test_first_user.c" "$root/kernel/exec/first_user.c"
rc=0; "$out/t" > "$out/t.log" || rc=1
rg -v '^AXV-TEST PASS' "$out/t.log" || true
# mutation control: drop every ax_aspace_destroy(as) call from a copy of first_user.c
sed 's/ax_aspace_destroy(as);//g' "$root/kernel/exec/first_user.c" > "$out/mut.c"
cmp -s "$out/mut.c" "$root/kernel/exec/first_user.c" && { echo "AXV-TEST FAIL mutation did not change the source"; rc=1; }
$cc -I"$root/kernel/exec" -o "$out/tm" "$here/test_first_user.c" "$out/mut.c"
if "$out/tm" > "$out/tm.log" 2>&1; then echo "AXV-TEST FAIL control_missing_destroy_not_detected"; rc=1; else echo "AXV-TEST PASS control_missing_destroy_detected ($(rg -c 'AXV-TEST FAIL' "$out/tm.log") failing checks)"; fi
exit $rc
