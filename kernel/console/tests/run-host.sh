#!/bin/sh
# SPDX-License-Identifier: MIT
# Core dumps are disabled for every build and test binary: a crashing test must
# never create a coredumpctl entry (desktop crash notifications). Suites must
# fail by exit status and AXV-TEST FAIL markers, never by crashing.
ulimit -c 0
# Build and run all host unit suites in kernel/console/tests/test_*.c.
# Host tested only: nothing here runs in a booted Axiovarn kernel.
# Each test file lists extra sources on a line "// AXT-SRC: ../a.c ../b.c"
# (relative to this dir). A line "// AXT-EXPECT-FAIL: ..." means the suite
# is a harness self-check that must exit nonzero.
# Env: CC (default cc), OUT (default <repo>/build/host-tests), CFLAGS_EXTRA.
# Exit 0 only if every suite behaves as expected and AXV-TEST markers are valid.
cd "$(dirname "$0")" || exit 2
ROOT=$(cd ../../.. && pwd)
CC=${CC:-cc}
OUT=${OUT:-$ROOT/build/host-tests}
mkdir -p "$OUT" || exit 2
INC="-I. -I$ROOT/kernel/include -I$ROOT/kernel/console"
tot=0; bad=0
# Suites: tests/test_*.c plus entries in tests/external.txt, one per line:
#   <test.c path rel. to tests/> : <extra sources...>
# (for suites that print their own AXV-TEST markers without axtest.h)
LIST=$(ls test_*.c 2>/dev/null)
[ -f external.txt ] && LIST="$LIST
$(sed -n 's/^\([^#:][^:]*\):.*/\1/p' external.txt | sed 's/[ ]*$//')"
for t in $LIST; do
	[ -e "$t" ] || { echo "MISSING $t"; bad=$((bad+1)); continue; }
	name=$(basename "${t%.c}"); tot=$((tot+1))
	src=$(sed -n 's,^// AXT-SRC:[ ]*,,p' "$t" | head -n1)
	ext=$(grep -F "$t" external.txt 2>/dev/null | sed -n 's/^[^:]*:[ ]*//p' | head -n1)
	[ -n "$ext" ] && src=$ext
	expfail=$(grep -c '^// AXT-EXPECT-FAIL' "$t")
	if ! $CC -std=gnu11 -Wall -Wextra -g -O0 $INC $CFLAGS_EXTRA -o "$OUT/$name" "$t" $src 2> "$OUT/$name.cc.log"; then
		echo "BUILD-FAIL $name (see $OUT/$name.cc.log)"; cat "$OUT/$name.cc.log"; bad=$((bad+1)); continue
	fi
	"$OUT/$name" > "$OUT/$name.out" 2> "$OUT/$name.err"; rc=$?
	cat "$OUT/$name.out"
	# validate marker structure
	suite=$(sed -n 's/^AXV-TEST BEGIN //p' "$OUT/$name.out")
	endline=$(grep -c "^AXV-TEST END $suite pass=[0-9]* fail=[0-9]* skip=[0-9]*$" "$OUT/$name.out")
	nfail=$(grep -c "^AXV-TEST FAIL " "$OUT/$name.out")
	if [ -z "$suite" ] || [ "$endline" != 1 ]; then
		echo "HARNESS-ERROR $name: missing BEGIN/END markers (crash? rc=$rc)"; cat "$OUT/$name.err"; bad=$((bad+1)); continue
	fi
	if [ "$expfail" = 1 ]; then
		if [ $rc -ne 0 ] && [ "$nfail" -ge 1 ]; then echo "# $name: failed as expected (self-check ok)"; else echo "HARNESS-ERROR $name: expected failure not reported"; bad=$((bad+1)); fi
	elif [ $rc -ne 0 ] || [ "$nfail" -ne 0 ]; then
		cat "$OUT/$name.err"; bad=$((bad+1))
	fi
done
echo "# host tested only: $tot suites, $bad problem(s)"
[ $bad -eq 0 ]
