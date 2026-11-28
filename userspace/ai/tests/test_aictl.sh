#!/bin/sh
# SPDX-License-Identifier: MIT
# test_aictl.sh: tests for aictl (T040 phase 0, owner L13-W03).
# HOST-TESTED only: runs on the host against scratch roots made with mktemp.
# Never run inside Axiovarn or QEMU. Never writes to the real /.
# Usage: AICTL=path/to/aictl sh userspace/ai/tests/test_aictl.sh
set -u
here=$(cd "$(dirname "$0")" && pwd)
AICTL=${AICTL:-$here/../build/aictl}
if [ ! -x "$AICTL" ]; then
	echo "FAIL: aictl binary not found at $AICTL (build it first or set AICTL)"
	exit 1
fi
echo "test_aictl: HOST-TESTED (scratch roots under \$TMPDIR, not Axiovarn, not QEMU)"

base=$(mktemp -d "${TMPDIR:-/tmp}/aictl-test.XXXXXX") || exit 1
case $base in /|"") echo "FAIL: bad scratch dir"; exit 1;; esac
bg=""
cleanup() {
	[ -n "$bg" ] && kill -KILL $bg 2>/dev/null
	rm -rf "$base"
}
trap cleanup EXIT INT TERM

pass=0
fail=0
ok() { pass=$((pass + 1)); echo "ok   $1"; }
bad() { fail=$((fail + 1)); echo "FAIL $1"; }

# expect_rc NAME WANT_RC cmd...
expect_rc() {
	name=$1; want=$2; shift 2
	out=$("$@" 2>"$base/stderr")
	rc=$?
	if [ "$rc" -eq "$want" ]; then ok "$name"; else bad "$name (rc=$rc want=$want out='$out' err='$(cat "$base/stderr")')"; fi
}
# expect_eq NAME WANT GOT
expect_eq() {
	if [ "$2" = "$3" ]; then ok "$1"; else bad "$1 (want '$2' got '$3')"; fi
}
newroot() { r=$(mktemp -d "$base/root.XXXXXX"); echo "$r"; }

# 1. usage
expect_rc "no arguments is usage error" 1 "$AICTL"
expect_rc "unknown command is usage error" 1 "$AICTL" frobnicate
expect_rc "unknown option is usage error" 1 "$AICTL" --bogus status
expect_rc "extra argument is usage error" 1 "$AICTL" status extra

# 2. fail closed on an empty root
r=$(newroot)
expect_eq "missing ceiling reads disabled" "disabled" "$("$AICTL" --root "$r" mode)"
st=$("$AICTL" --root "$r" status)
expect_eq "status on empty root" "ceiling: disabled
effective: disabled
state: unknown" "$st"

# 3. set-ceiling raise and lower on a scratch root (no privilege needed)
expect_rc "raise to assistant on scratch root" 0 "$AICTL" --root "$r" set-ceiling assistant
expect_eq "ceiling file content" "assistant" "$(cat "$r/etc/ai/mode")"
expect_eq "mode after raise" "assistant" "$("$AICTL" --root "$r" mode)"
expect_rc "raise to integrated" 0 "$AICTL" --root "$r" set-ceiling integrated
expect_eq "mode integrated" "integrated" "$("$AICTL" --root "$r" mode)"
expect_rc "lower to assistant" 0 "$AICTL" --root "$r" set-ceiling assistant
expect_rc "trailing slash in root is fine" 0 "$AICTL" --root "$r/" set-ceiling integrated
expect_eq "ceiling written once, one line" "1" "$(wc -l < "$r/etc/ai/mode" | tr -d ' ')"
expect_eq "no temp files left behind" "mode" "$(ls -A "$r/etc/ai")"

# 4. refusals
before=$(cat "$r/etc/ai/mode")
expect_rc "autonomous refused in phase 0" 2 "$AICTL" --root "$r" set-ceiling autonomous
expect_eq "autonomous refusal leaves ceiling alone" "$before" "$(cat "$r/etc/ai/mode")"
expect_rc "invalid mode refused" 2 "$AICTL" --root "$r" set-ceiling bogus
expect_rc "off is not valid for the ceiling" 2 "$AICTL" --root "$r" set-ceiling off
expect_rc "uppercase is invalid" 2 "$AICTL" --root "$r" set-ceiling Assistant
expect_eq "refusals leave ceiling alone" "$before" "$(cat "$r/etc/ai/mode")"
expect_rc "set-ceiling needs an argument" 1 "$AICTL" --root "$r" set-ceiling

# 5. corrupt ceiling fails closed
printf 'garbage\n' > "$r/etc/ai/mode"
expect_eq "invalid ceiling reads disabled" "disabled" "$("$AICTL" --root "$r" mode)"
: > "$r/etc/ai/mode"
expect_eq "empty ceiling reads disabled" "disabled" "$("$AICTL" --root "$r" mode)"

# 6. layers: min of cmdline, ceiling, user; cap at integrated
r2=$(newroot)
"$AICTL" --root "$r2" set-ceiling integrated >/dev/null
echo "quiet ai=assistant splash" > "$base/cmdline"
expect_eq "cmdline lowers effective" "assistant" "$("$AICTL" --root "$r2" --cmdline-file "$base/cmdline" mode)"
echo "ai=off" > "$base/cmdline"
expect_eq "ai=off alias gives disabled" "disabled" "$("$AICTL" --root "$r2" --cmdline-file "$base/cmdline" mode)"
echo "ai=bogus" > "$base/cmdline"
expect_eq "invalid cmdline value gives disabled" "disabled" "$("$AICTL" --root "$r2" --cmdline-file "$base/cmdline" mode)"
echo "quiet" > "$base/cmdline"
expect_eq "no ai= token imposes no limit" "integrated" "$("$AICTL" --root "$r2" --cmdline-file "$base/cmdline" mode)"
expect_eq "missing cmdline file imposes no limit" "integrated" "$("$AICTL" --root "$r2" --cmdline-file "$base/nonexistent" mode)"
echo assistant > "$base/user"
expect_eq "user layer lowers effective" "assistant" "$("$AICTL" --root "$r2" --user-config "$base/user" mode)"
echo autonomous > "$base/user"
expect_eq "user layer cannot raise" "integrated" "$("$AICTL" --root "$r2" --user-config "$base/user" mode)"
expect_eq "missing user file imposes no limit" "integrated" "$("$AICTL" --root "$r2" --user-config "$base/nonexistent" mode)"
echo "ai=assistant" > "$base/cmdline"
st=$("$AICTL" --root "$r2" --cmdline-file "$base/cmdline" status)
case $st in
*"ceiling: integrated"*"effective: assistant"*) ok "status shows ceiling and effective separately";;
*) bad "status layers ($st)";;
esac

# 7. status reads the service state written by axai
mkdir -p "$r2/ai/status"
echo running > "$r2/ai/status/state"
case $("$AICTL" --root "$r2" status) in *"state: running"*) ok "status shows running";; *) bad "status running";; esac
echo stopped > "$r2/ai/status/state"
case $("$AICTL" --root "$r2" status) in *"state: stopped"*) ok "status shows stopped";; *) bad "status stopped";; esac
echo weird > "$r2/ai/status/state"
case $("$AICTL" --root "$r2" status) in *"state: unknown"*) ok "status maps odd state to unknown";; *) bad "status odd state";; esac

# 8. raising on the real / is refused without writing (only when it is safe to try)
if [ "$(id -u)" -ne 0 ]; then
	real=$("$AICTL" --root / mode 2>/dev/null)
	case $real in
	integrated|autonomous) echo "skip raise-on-/ test: real ceiling is already $real";;
	*)
		expect_rc "raise on / refused for non-root" 2 "$AICTL" set-ceiling integrated
		expect_rc "raise on / refused with --yes for non-root" 2 "$AICTL" --yes set-ceiling integrated
		;;
	esac
else
	echo "skip raise-on-/ test: running as root, not touching the real /"
fi

# 9. stop: sets the ceiling to disabled and sends SIGTERM only to axai
r3=$(newroot)
"$AICTL" --root "$r3" set-ceiling integrated >/dev/null
mkdir -p "$r3/ai/runtime"
sleepbin=$(command -v sleep)
cp "$sleepbin" "$base/axai" || { bad "cannot make fake axai"; }
"$base/axai" 300 &
bg=$!
echo "$bg" > "$r3/ai/runtime/axai.pid"
expect_rc "stop with a running axai" 0 "$AICTL" --root "$r3" stop
expect_eq "stop sets ceiling disabled" "disabled" "$(cat "$r3/etc/ai/mode")"
wait "$bg" 2>/dev/null
rc=$?
expect_eq "axai died of SIGTERM (143)" "143" "$rc"
bg=""
expect_rc "stop is idempotent with a stale pid" 0 "$AICTL" --root "$r3" stop
expect_eq "ceiling still disabled" "disabled" "$(cat "$r3/etc/ai/mode")"

# stop must not signal a process that is not axai
"$sleepbin" 300 &
bg=$!
echo "$bg" > "$r3/ai/runtime/axai.pid"
"$AICTL" --root "$r3" set-ceiling assistant >/dev/null
expect_rc "stop with pid of another program" 0 "$AICTL" --root "$r3" stop
if kill -0 "$bg" 2>/dev/null; then ok "unrelated process was not signalled"; else bad "unrelated process was killed"; fi
expect_eq "ceiling disabled after stop" "disabled" "$(cat "$r3/etc/ai/mode")"
kill -KILL "$bg" 2>/dev/null; wait "$bg" 2>/dev/null; bg=""

# stop with missing or bad pid files
r4=$(newroot)
expect_rc "stop with no pid file" 0 "$AICTL" --root "$r4" stop
expect_eq "stop created ceiling disabled" "disabled" "$(cat "$r4/etc/ai/mode")"
mkdir -p "$r4/ai/runtime"
for junk in "abc" "0" "1" "-5" "99999999999999999999" ""; do
	printf '%s\n' "$junk" > "$r4/ai/runtime/axai.pid"
	expect_rc "stop with junk pid file '$junk'" 0 "$AICTL" --root "$r4" stop
done

# 10. store commands call into the store layer
r5=$(newroot)
expect_rc "check-store fails on an empty root" 3 "$AICTL" --root "$r5" check-store
expect_rc "init-store succeeds" 0 "$AICTL" --root "$r5" init-store
expect_rc "check-store passes after init" 0 "$AICTL" --root "$r5" check-store

echo "test_aictl: $pass passed, $fail failed (HOST-TESTED)"
[ "$fail" -eq 0 ]
