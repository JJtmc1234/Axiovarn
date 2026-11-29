#!/bin/sh
# SPDX-License-Identifier: MIT
# tests/host/run-all.sh entry (L05-W08): scheduler-side layout asserts for struct ax_percpu, clang + gcc, with and without -DAX_SPIN_DEBUG,
# -Wall -Wextra -Werror, plus a negative control (one expected offset changed in a scratch copy must fail to compile with that field's name).
# Contract: cwd = repo root, writes ONLY under $AX_TMP, exit 0 pass / 77 skip / other fail.
# SKIP (rc 77, with a clear line, never PASS) when ax/percpu.h in the include dir does not have the scheduler fields (a checkout older than
# agent/L04-W02-percpu3 f434bc0c; main has them, so on main this runs for real). Test hook: AXV_PL_INC=<dir> uses another include dir (e.g. a scratch checkout of that branch).
set -u
cd "$(dirname "$0")/../../.." || exit 2
: "${AX_TMP:?run.sh must be started by tests/host/run-all.sh (AX_TMP unset)}"
INC=${AXV_PL_INC:-kernel/include}
D=tests/host/percpu-layout
if [ ! -f "$INC/ax/percpu.h" ] || ! grep -q 'pending_unlock' "$INC/ax/percpu.h" 2>/dev/null \
   || ! grep -q 'active_aspace' "$INC/ax/percpu.h" 2>/dev/null || ! grep -q 'rq_lock' "$INC/ax/percpu.h" 2>/dev/null \
   || [ ! -f "$INC/ax/spinlock.h" ]; then
	echo "AXV-TEST SKIP percpu_layout (ax/percpu.h or ax/spinlock.h in $INC lacks the scheduler fields: needs agent/L04-W02-percpu3 f434bc0c and agent/L04-W04-spin rev 3 2cfbfb1b)"
	exit 77
fi
A=$(cd "$AX_TMP" && pwd -P) || exit 2
fail=0
ran=0
for CC in clang gcc; do
	command -v "$CC" >/dev/null 2>&1 || { echo "AXV-TEST FAIL percpu_layout.$CC-missing (the test needs both clang and gcc)"; fail=1; continue; }
	for DBG in "" -DAX_SPIN_DEBUG; do
		tag="$CC${DBG:+-debug}"
		if $CC -std=gnu11 -Wall -Wextra -Werror $DBG -I"$INC" -I"$D" -O1 "$D/test_percpu_layout.c" -o "$A/pl-$tag" 2>"$A/pl-$tag.err"; then
			if "$A/pl-$tag" >"$A/pl-$tag.out"; then echo "AXV-TEST PASS percpu_layout.$tag-compile-and-run"; ran=$((ran+1))
			else echo "AXV-TEST FAIL percpu_layout.$tag-run"; cat "$A/pl-$tag.out"; fail=1; fi
		else
			echo "AXV-TEST FAIL percpu_layout.$tag-compile"; head -5 "$A/pl-$tag.err"; fail=1
		fi
	done
done
# negative control: a scratch copy of the header with ONE expected offset changed must not compile, and the message must name the field
N="$A/neg"; mkdir -p "$N" || exit 2
sed 's/X(pending_unlock, 96,  8)/X(pending_unlock, 104, 8)/' "$D/percpu_layout_asserts.h" > "$N/percpu_layout_asserts.h"
if cmp -s "$D/percpu_layout_asserts.h" "$N/percpu_layout_asserts.h"; then
	echo "AXV-TEST FAIL percpu_layout.negative-control-not-applied (sed did not change the header)"; fail=1
else
	cp "$D/test_percpu_layout.c" "$N/test_percpu_layout.c"
	if cc_out=$(${CC_NEG:-gcc} -std=gnu11 -Wall -Wextra -Werror -I"$INC" -I"$N" "$N/test_percpu_layout.c" -o "$N/t" 2>&1); then
		echo "AXV-TEST FAIL percpu_layout.negative-control (a wrong offset still compiled)"; fail=1
	elif echo "$cc_out" | grep -q 'ax_percpu.pending_unlock offset != 104'; then
		echo "AXV-TEST PASS percpu_layout.negative-control-caught (compile failed with: ax_percpu.pending_unlock offset != 104)"
	else
		echo "AXV-TEST FAIL percpu_layout.negative-control (failed, but not with the field's assert message)"; echo "$cc_out" | head -3; fail=1
	fi
fi
[ "$ran" = 4 ] || { echo "AXV-TEST FAIL percpu_layout.coverage ($ran of 4 compile+run combinations ran)"; fail=1; }
exit $fail
