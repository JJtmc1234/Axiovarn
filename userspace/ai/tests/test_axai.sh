#!/bin/sh
# SPDX-License-Identifier: MIT
# test_axai.sh: host tests for userspace/ai/src/axai.c (T040, L13-W02).
# HOST-TESTED: runs on the host against a scratch --root. Never run inside Axiovarn or QEMU.
# Uses only SIGTERM and SIGKILL. Every wait is bounded. Scratch lives under mktemp.
#
# Env: AXAI=/path/to/built/axai to test an existing binary. Otherwise the test compiles
#      src/axai.c with AICFG_SRC (default src/aicfg.c) into its scratch dir.

HERE=$(cd "$(dirname "$0")" && pwd)
AIDIR=$(dirname "$HERE")
SCRATCH=$(mktemp -d "${TMPDIR:-/tmp}/test_axai.XXXXXX") || exit 2
PIDS=""
PASS=0
FAIL=0

cleanup() {
	for p in $PIDS; do kill -KILL "$p" 2>/dev/null; done
	rm -rf "$SCRATCH"
}
trap cleanup EXIT INT TERM

ok() { PASS=$((PASS + 1)); echo "PASS $1"; }
bad() { FAIL=$((FAIL + 1)); echo "FAIL $1${2:+: $2}"; }
check() { # check NAME CONDITION-COMMAND...
	n=$1; shift
	if "$@"; then ok "$n"; else bad "$n"; fi
}

echo "HOST-TESTED axai (scratch root only, not run in Axiovarn or QEMU)"

BIN=${AXAI:-}
if [ -z "$BIN" ]; then
	SRC=${AICFG_SRC:-$AIDIR/src/aicfg.c}
	if [ ! -f "$SRC" ]; then
		echo "BLOCKED: $SRC missing (W01 aicfg.c not merged). Set AICFG_SRC or AXAI."
		exit 2
	fi
	BIN=$SCRATCH/axai
	cc -std=c11 -Wall -Wextra -Werror -I"$AIDIR/include" -o "$BIN" \
		"$AIDIR/src/axai.c" "$SRC" || { echo "FAIL build"; exit 1; }
fi

new_root_bare() { R=$(mktemp -d "$SCRATCH/root.XXXXXX"); }
new_root() { new_root_bare; mkdir -p "$R/etc/ai"; }
set_ceiling() { printf '%s\n' "$1" > "$R/etc/ai/mode"; }
content() { cat "$1" 2>/dev/null; }
tree() { (cd "$R" && find . -mindepth 1 | LC_ALL=C sort); }

# wait_for FILE VALUE: up to 5 s
wait_for() {
	i=0
	while [ $i -lt 100 ]; do
		[ "$(content "$1")" = "$2" ] && return 0
		sleep 0.05; i=$((i + 1))
	done
	return 1
}
# wait_gone PID: up to 5 s
wait_gone() {
	i=0
	while [ $i -lt 100 ]; do
		kill -0 "$1" 2>/dev/null || return 0
		sleep 0.05; i=$((i + 1))
	done
	return 1
}
start() { # start args...; sets PID
	"$BIN" --root "$R" --interval-ms 100 "$@" &
	PID=$!
	PIDS="$PIDS $PID"
}

# 1. static: no socket, thread, exec or network symbols imported
if command -v nm >/dev/null 2>&1; then
	if nm -u "$BIN" 2>/dev/null | grep -Eqw 'socket|connect|bind|listen|accept|getaddrinfo|execve|execv|execvp|fork|vfork|system|popen|pthread_create|clone'; then
		bad no_forbidden_symbols
	else
		ok no_forbidden_symbols
	fi
else
	echo "SKIP no_forbidden_symbols (nm not found)"
fi

# 2. disabled by missing ceiling: exits 0, exact file set, nothing else
new_root_bare
timeout 10 "$BIN" --root "$R"; rc=$?
check disabled_missing_exit0 [ $rc -eq 0 ]
check disabled_mode_file [ "$(content "$R/ai/mode")" = disabled ]
check disabled_status_mode [ "$(content "$R/ai/status/mode")" = disabled ]
check disabled_state_stopped [ "$(content "$R/ai/status/state")" = stopped ]
check disabled_mode_0444 [ "$(stat -c %a "$R/ai/mode")" = 444 ]
check disabled_only_expected_files [ "$(tree)" = "$(printf '%s\n' ./ai ./ai/mode ./ai/status ./ai/status/mode ./ai/status/state)" ]
check disabled_no_pid_file [ ! -e "$R/ai/runtime" ]

# 3. disabled by invalid ceiling (fail closed) and by cmdline ai=off
new_root; set_ceiling bogus
timeout 10 "$BIN" --root "$R"; rc=$?
check invalid_ceiling_exit0 [ $rc -eq 0 ]
check invalid_ceiling_disabled [ "$(content "$R/ai/mode")" = disabled ]

new_root; set_ceiling integrated
echo "quiet ai=off root=/dev/x" > "$SCRATCH/cmdline"
timeout 10 "$BIN" --root "$R" --cmdline-file "$SCRATCH/cmdline"; rc=$?
check cmdline_off_exit0 [ $rc -eq 0 ]
check cmdline_off_disabled [ "$(content "$R/ai/mode")" = disabled ]
check cmdline_off_state_stopped [ "$(content "$R/ai/status/state")" = stopped ]

# 4. running mode: layers, change detection, cap
new_root; set_ceiling assistant
start
check running_state wait_for "$R/ai/status/state" running
check running_mode_assistant [ "$(content "$R/ai/mode")" = assistant ]
check running_pid_file [ "$(content "$R/ai/runtime/axai.pid")" = "$PID" ]
check running_mode_0444 [ "$(stat -c %a "$R/ai/mode")" = 444 ]
set_ceiling integrated
check reacts_to_ceiling_raise wait_for "$R/ai/mode" integrated
set_ceiling autonomous
sleep 0.5
check autonomous_capped_at_integrated [ "$(content "$R/ai/mode")" = integrated ]
kill -TERM "$PID"
wait "$PID"; rc=$?
check sigterm_exit0 [ $rc -eq 0 ]
check sigterm_state_stopped [ "$(content "$R/ai/status/state")" = stopped ]
check sigterm_pid_file_removed [ ! -e "$R/ai/runtime/axai.pid" ]

# user layer lowers; cmdline layer lowers; SIGINT stops cleanly
new_root; set_ceiling integrated
printf 'assistant\n' > "$SCRATCH/user"
start --user-config "$SCRATCH/user"
check user_layer_lowers wait_for "$R/ai/mode" assistant
kill -INT "$PID"
wait "$PID"; rc=$?
check sigint_exit0 [ $rc -eq 0 ]
check sigint_state_stopped [ "$(content "$R/ai/status/state")" = stopped ]

# lowering the ceiling to disabled while running: clean exit 0 on its own
new_root; set_ceiling integrated
start
wait_for "$R/ai/status/state" running
set_ceiling disabled
check self_stops_when_disabled wait_gone "$PID"
wait "$PID"; rc=$?
check disabled_while_running_exit0 [ $rc -eq 0 ]
check disabled_while_running_mode [ "$(content "$R/ai/mode")" = disabled ]
check disabled_while_running_state [ "$(content "$R/ai/status/state")" = stopped ]

# 5. SIGKILL leaves a stale state; a new instance recovers
new_root; set_ceiling assistant
start
wait_for "$R/ai/status/state" running
kill -KILL "$PID"
wait "$PID" 2>/dev/null
check sigkill_leaves_running_state [ "$(content "$R/ai/status/state")" = running ]
start
check restart_after_sigkill wait_for "$R/ai/runtime/axai.pid" "$PID"
kill -TERM "$PID"
wait "$PID"; rc=$?
check restart_sigterm_exit0 [ $rc -eq 0 ]

# 5b. --once publishes once with state=stopped, no loop, no pid file
new_root; set_ceiling assistant
timeout 10 "$BIN" --once --root "$R"; rc=$?
check once_exit0 [ $rc -eq 0 ]
check once_mode [ "$(content "$R/ai/mode")" = assistant ]
check once_state_stopped [ "$(content "$R/ai/status/state")" = stopped ]
check once_no_runtime [ ! -e "$R/ai/runtime" ]

# 6. bad arguments
"$BIN" --bogus x >/dev/null 2>&1; rc=$?
check bad_arg_exit1 [ $rc -eq 1 ]

echo "HOST-TESTED axai: pass=$PASS fail=$FAIL"
[ $FAIL -eq 0 ]
