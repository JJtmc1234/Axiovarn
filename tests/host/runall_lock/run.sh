#!/bin/sh
# SPDX-License-Identifier: MIT
# Proves tests/host/run-all.sh serializes machine-wide runs. Fake suites only, private lock file.
# Exit 0 pass, 77 skip, 1 fail. Label: HOST-TESTED. Scratch only under $AX_TMP.
cd "$(dirname "$0")/../../.." || exit 2
ROOT=$(pwd -P)
command -v flock >/dev/null 2>&1 || { echo "flock not installed"; exit 77; }
BASE=${AX_TMP:-$HOME/.cache/axiovarn/runall-lock-test}
mkdir -p "$BASE" || exit 2
T=$(mktemp -d "$BASE/rl.XXXXXX") || exit 2
trap 'rm -rf "$T"' EXIT INT TERM HUP
fail=0
# chk <label>: reads the verdict from the exit status of the command given after it
no() { ! "$@"; }
chk() { l=$1; shift; if "$@"; then echo "  ok   - $l"; else echo "  FAIL - $l"; fail=1; fi; }

# Fake suite tree: one suite that holds a critical section for 2 s and flags any overlap via a mkdir mutex.
mkdir -p "$T/suites/crit"
cat >"$T/suites/crit/run.sh" <<'EOS'
#!/bin/sh
if ! mkdir "$RL_BUSY" 2>/dev/null; then echo OVERLAP >>"$RL_LOG"; exit 1; fi
echo "start $RL_TAG" >>"$RL_LOG"
sleep 2
echo "end $RL_TAG" >>"$RL_LOG"
rmdir "$RL_BUSY"
EOS
RL_LOG=$T/log; RL_BUSY=$T/busy; AX_RUNALL_LOCK_FILE=$T/lock; AX_HOST_TESTS_DIR=$T/suites
export RL_LOG RL_BUSY AX_RUNALL_LOCK_FILE AX_HOST_TESTS_DIR
: >"$RL_LOG"
runone() {  # tag, outfile; AX_NO_RUNALL_LOCK is unset because we may be inside a locked run-all
    RL_TAG=$1 AX_CACHE=$T/c-$1 env -u AX_NO_RUNALL_LOCK sh "$ROOT/tests/host/run-all.sh" >"$2" 2>&1
}

echo "runall_lock: two parallel runs must not overlap"
runone A "$T/a.out" & pa=$!
runone B "$T/b.out" & pb=$!
wait $pa; ra=$?; wait $pb; rb=$?
chk "both runs exit 0 (rc $ra $rb)" [ "$ra$rb" = 00 ]
chk "suites never overlapped" no grep -q OVERLAP "$RL_LOG"
chk "each run executed its suite once" [ "$(grep -c '^start' "$RL_LOG")" = 2 ] 
seq=$(sed 's/ .*//' "$RL_LOG" | tr '\n' ' ')
chk "start/end strictly alternate (got: $seq)" [ "$seq" = "start end start end " ]
n=$(cat "$T/a.out" "$T/b.out" | grep -c '^run-all: waiting for lock held by [0-9]')
chk "exactly one run printed the waiting line with a pid (got $n)" [ "$n" = 1 ]

echo "runall_lock: AX_NO_RUNALL_LOCK=1 bypasses the lock"
: >"$RL_LOG"
runone H "$T/h.out" & ph=$!
sleep 0.5
s=$(date +%s)
RL_BUSY=$T/busy-bypass RL_TAG=X AX_CACHE=$T/c-X AX_NO_RUNALL_LOCK=1 sh "$ROOT/tests/host/run-all.sh" >"$T/x.out" 2>&1; rx=$?
e=$(date +%s)
wait $ph
chk "bypass run exits 0 (rc $rx)" [ "$rx" = 0 ]
chk "bypass run did not wait" no grep -q 'waiting for lock' "$T/x.out"
chk "bypass run finished in $((e - s)) s while the lock was held" [ $((e - s)) -lt 4 ]

echo "runall_lock: lock is released and nested runs do not deadlock"
rm -rf "$T/busy" "$T/busy-bypass"
RL_TAG=N AX_CACHE=$T/c-N timeout 60 env -u AX_NO_RUNALL_LOCK sh -c 'sh "$1" >/dev/null 2>&1; sh "$1"' _ "$ROOT/tests/host/run-all.sh" >"$T/n.out" 2>&1; rn=$?
chk "back to back runs release the lock (rc $rn)" [ "$rn" = 0 ]
nested=$(RL_TAG=M AX_CACHE=$T/c-M timeout 60 sh -c 'AX_NO_RUNALL_LOCK=1; export AX_NO_RUNALL_LOCK; exec 9>>"$AX_RUNALL_LOCK_FILE"; flock -n 9 || exit 3; sh "$1" >/dev/null 2>&1; echo $?' _ "$ROOT/tests/host/run-all.sh")
chk "nested run under a held lock with AX_NO_RUNALL_LOCK=1 does not deadlock (rc $nested)" [ "$nested" = 0 ]

[ $fail -eq 0 ] && echo "runall_lock: all passed (HOST-TESTED)"
exit $fail
