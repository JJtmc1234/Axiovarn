#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Boot smoke test (T001). Owner: L06-W07. Thin on purpose.
#
# Boots the ISO headless through scripts/run-qemu.sh, captures serial to a log,
# and passes only if the REAL log contains the banner. AXV-TEST markers are NOT
# parsed here: if the log has any, they are judged by L08's tests/boot/axv_parse.py.
#
# Exit codes: 0 pass, 1 fail, 2 timeout.
#
# Usage:
#   smoke.sh [-i ISO] [-t SECS] [-l LOG] [-b BANNER] [-p]   boot and judge
#     -p  (--no-panic) also FAIL if the log shows a kernel panic or "[exception]" line.
#         Opt-in: the arch selftest build prints "[exception] #BP" on purpose.
#   smoke.sh -c LOG                                    judge an existing log, no QEMU
# Env: RUN_QEMU      runner (default scripts/run-qemu.sh)
#      RUN_QEMU_ARGS extra runner args (e.g. --no-kvm). Runner stderr goes to LOG.runner.
#      SMOKE_TIMEOUT default for -t (non-negative integer, default 60)
#      SETTLE        quiet seconds after the banner before finishing (default 2)
#      AXV_PARSE     marker parser (default tests/boot/axv_parse.py)
#      SMOKE_HARNESS=1  exec tests/boot/axv-test tests/boot/cases/boot-smoke.case instead
set -u

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
ISO="${ISO:-$ROOT/build/axiovarn.iso}"
TIMEOUT="${SMOKE_TIMEOUT:-60}" LOG="" CHECK_ONLY=""
BANNER="Axiovarn kernel booted"
RUN_QEMU="${RUN_QEMU:-$ROOT/scripts/run-qemu.sh}"
RUN_QEMU_ARGS="${RUN_QEMU_ARGS:-}"
SETTLE="${SETTLE:-2}"
AXV_PARSE="${AXV_PARSE:-$ROOT/tests/boot/axv_parse.py}"

NO_PANIC=0
while getopts "i:t:l:b:c:p" o; do
  case $o in
    i) ISO=$OPTARG ;; t) TIMEOUT=$OPTARG ;; l) LOG=$OPTARG ;;
    b) BANNER=$OPTARG ;; c) CHECK_ONLY=$OPTARG ;; p) NO_PANIC=1 ;;
    *) awk 'NR>2 { if (/^#/) { sub(/^# ?/, ""); print } else exit }' "$0"; exit 1 ;;
  esac
done

# Opt-in handoff to L08's harness once it exists (SMOKE_HARNESS=1). Standalone stays the default.
if [ "${SMOKE_HARNESS:-0}" = 1 ]; then
  H="$ROOT/tests/boot/axv-test"; C="$ROOT/tests/boot/cases/boot-smoke.case"
  if [ -x "$H" ] && [ -r "$C" ]; then exec "$H" "$C"; fi
  echo "smoke: SMOKE_HARNESS=1 but $H or $C missing" >&2; exit 1
fi

# -t / SMOKE_TIMEOUT must be a non-negative integer. Bad value: usage message, exit 1
# (exit 2 means "timeout", so it is not used for usage errors).
case $TIMEOUT in
  ''|*[!0-9]*) echo "smoke: bad timeout '$TIMEOUT': -t/SMOKE_TIMEOUT must be a non-negative integer (seconds)" >&2
               echo "usage: smoke.sh [-i ISO] [-t SECS] [-l LOG] [-b BANNER] [-p] | -c LOG" >&2; exit 1 ;;
esac

has_banner() { grep -aqF -- "$BANNER" "$1"; }

# Readable tail of a log: strip ANSI CSI escapes and CRs.
clean_tail() { tail -n "${2:-5}" "$1" | sed -E 's/\x1b\[[0-9;?=]*[A-Za-z]//g' | tr -d '\r'; }

# Strings from kernel/core/panic.c and kernel/arch/x86_64/exception.c; substring match.
PANIC_PATTERNS=("AXIOVARN PANIC" "AXIOVARN KERNEL PANIC" "PANIC inside panic path" "[exception]")
panic_hit() { local pat; for pat in "${PANIC_PATTERNS[@]}"; do grep -aqF -- "$pat" "$1" && { echo "$pat"; return 0; }; done; return 1; }

# final verdict on a finished log; returns 0/1
verdict() {
  local f=$1
  if [ "$NO_PANIC" = 1 ] && hit=$(panic_hit "$f"); then
    echo "smoke: FAIL panic/exception in log: '$hit'"; return 1
  fi
  if ! has_banner "$f"; then echo "smoke: FAIL banner '$BANNER' not in serial log"; return 1; fi
  if grep -aqF 'AXV-TEST ' "$f"; then
    if [ -r "$AXV_PARSE" ]; then
      if ! python3 -I "$AXV_PARSE" "$f"; then echo "smoke: FAIL AXV-TEST markers rejected by axv_parse.py"; return 1; fi
    else
      echo "smoke: FAIL log has AXV-TEST markers but $AXV_PARSE is missing; not judging them"; return 1
    fi
  fi
  [ "${2:-}" = defer ] && { echo "smoke: banner seen"; return 0; }
  echo "smoke: PASS banner seen"; return 0
}

if [ -n "$CHECK_ONLY" ]; then
  [ -r "$CHECK_ONLY" ] || { echo "smoke: cannot read $CHECK_ONLY" >&2; exit 1; }
  verdict "$CHECK_ONLY"; exit $?
fi

[ -r "$ISO" ] || { echo "smoke: ISO not found: $ISO (build with scripts/mkiso.sh)" >&2; exit 1; }
[ -x "$RUN_QEMU" ] || { echo "smoke: runner not executable: $RUN_QEMU" >&2; exit 1; }
[ -n "$LOG" ] || { mkdir -p "$ROOT/build"; LOG="$ROOT/build/smoke-serial.log"; }
: > "$LOG"

# Never graphical (Archie rule): --headless is always passed, and extra args may not change the display.
case " $RUN_QEMU_ARGS " in
  *" --display"*|*" -display"*|*" --gui"*|*" --gtk"*|*" --sdl"*|*" -vnc"*|*" --vnc"*|*" -spice"*|*" --spice"*|*" --no-headless"*)
    echo "smoke: refusing RUN_QEMU_ARGS that touch the display: $RUN_QEMU_ARGS" >&2; exit 1 ;;
esac

# W04 interface: run-qemu.sh --iso F --headless --serial-file LOG (QEMU writes LOG itself).
# shellcheck disable=SC2086
setsid "$RUN_QEMU" --iso "$ISO" --headless --serial-file "$LOG" $RUN_QEMU_ARGS >"$LOG.runner" 2>&1 &
PID=$!
# shellcheck disable=SC2329  # invoked through the EXIT trap below
cleanup() { kill -TERM -- "-$PID" 2>/dev/null; sleep 0.3; kill -KILL -- "-$PID" 2>/dev/null; }
trap cleanup EXIT

start=$SECONDS lastsize=-1 quiet_since=$SECONDS STOPPED_BY_US=0 RSTAT=""
while :; do
  # Runner ended by itself: take its exit status (0 or 33 are clean; anything else is a failure).
  if ! kill -0 "$PID" 2>/dev/null; then wait "$PID"; RSTAT=$?; break; fi
  size=$(stat -c %s "$LOG")
  [ "$size" != "$lastsize" ] && { lastsize=$size; quiet_since=$SECONDS; }
  # banner seen and output quiet for SETTLE s: stop QEMU and judge
  if has_banner "$LOG" && [ $((SECONDS - quiet_since)) -ge "$SETTLE" ]; then STOPPED_BY_US=1; break; fi
  if [ $((SECONDS - start)) -ge "$TIMEOUT" ]; then
    echo "smoke: TIMEOUT after ${TIMEOUT}s without banner (log: $LOG)"
    clean_tail "$LOG" | sed 's/^/smoke: log| /'
    exit 2
  fi
  sleep 0.5
done

echo "smoke: log: $LOG"
verdict "$LOG" defer; rc=$?
# Banner then crash/hang-exit: a runner that exited on its own must have exited 0 or 33.
# A runner still alive at the banner and stopped by us is a PASS (kernel idles after the banner).
if [ $rc -eq 0 ] && [ "$STOPPED_BY_US" -eq 0 ] && [ -n "$RSTAT" ]; then
  case $RSTAT in
    0|33) echo "smoke: runner exited by itself with status $RSTAT (ok)" ;;
    *) echo "smoke: FAIL runner exited with status $RSTAT after the banner (33 = guest pass, 0 = clean; 35 = guest fail)"; rc=1 ;;
  esac
fi
[ $rc -eq 0 ] && echo "smoke: PASS"
[ $rc -ne 0 ] && { clean_tail "$LOG" | sed 's/^/smoke: log| /'; clean_tail "$LOG.runner" | sed 's/^/smoke: runner| /'; }
exit $rc
