#!/bin/bash
# SPDX-License-Identifier: MIT
# Negative tests for axv-run-tests: each bad child must make the runner FAIL it.
# Usage: runner-negtest.sh <runner> <valid-tests-dir> <cc-and-flags...>
# e.g. runner-negtest.sh build-musl/axv-run-tests ../../build/userspace/tests \
#        clang --target=x86_64-unknown-linux-musl ... crt1.o ... libc.a crtn.o
# Work dir is under ~/.cache/axiovarn (never /tmp) and kept for inspection.
set -u
R=$1; V=$2; shift 2
W=$(mktemp -d "${AXV_CACHE:-$HOME/.cache/axiovarn/L05-W07}/negtest.XXXXXX") || exit 2
cp "$V"/* "$W"/
build() { name=$1; src=$2; printf '%s\n' "$src" > "$W/$name.c"; "${CCV[@]}" -o "$W/$name" "$W/$name.c" "${LIBS[@]}" || { echo "BUILD FAIL $name"; exit 2; }; }
# split args: everything is the compile+link command; CC flags first, link objects last (any order works)
CCV=("$@"); LIBS=()
build hello 'int main(void){return 0;}'                                              # silent exit 0
build string '#include <stdio.h>
int main(void){puts("AXV-TEST BEGIN string");puts("AXV-TEST PASS string.a");puts("AXV-TEST END string pass=5 fail=0 skip=0");return 0;}'
build errno_test '#include <stdio.h>
int main(void){puts("AXV-TEST BEGIN errno");puts("AXV-TEST PASS errno.a");puts("AXV-TEST END errno pass=1 fail=0 skip=0");puts("trailing");return 0;}'
build stdio '#include <stdio.h>
int main(void){puts("AXV-TEST BEGIN stdio");puts("AXV-TEST PASS stdio.a");puts("AXV-TEST END stdio pass=1 fail=0 skip=0");return 7;}'
build malloc_free '#include <stdio.h>
int main(void){puts("AXV-TEST BEGIN other");puts("AXV-TEST END other pass=0 fail=0 skip=0");return 0;}'
out=$("$R" "$W"); rc=$?
echo "$out" | grep -E '^runner:|AXV-TEST (PASS|FAIL) runner\.'
want="hello string errno_test stdio malloc_free"; ok=1
for t in $want; do echo "$out" | grep -q "AXV-TEST FAIL runner.$t" || { echo "NEGTEST BAD: $t not failed"; ok=0; }; done
echo "$out" | grep -q 'AXV-TEST PASS runner.argv_env' || { echo "NEGTEST BAD: untouched argv_env should pass"; ok=0; }
[ $rc -ne 0 ] || { echo "NEGTEST BAD: runner rc 0"; ok=0; }
[ $ok = 1 ] && echo "NEGTEST OK (workdir $W)" || exit 1
