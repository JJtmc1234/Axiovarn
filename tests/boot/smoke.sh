#!/usr/bin/env bash
# Boot smoke test (T001). Owner: L06-W07. Thin on purpose.
#
# Boots the ISO headless through scripts/run-qemu.sh, captures serial to a log,
# and passes only if the REAL log contains the banner. AXV-TEST markers are NOT
# parsed here: if the log has any, they are judged by L08's tests/boot/axv_parse.py.
#
# Exit codes: 0 pass, 1 fail, 2 timeout.
#
# Usage:
#   smoke.sh [-i ISO] [-t SECS] [-l LOG] [-b BANNER]   boot and judge
#   smoke.sh -c LOG                                    judge an existing log, no QEMU
# Env: RUN_QEMU      runner (default scripts/run-qemu.sh)
#      RUN_QEMU_ARGS extra runner args (e.g. --no-kvm). Runner stderr goes to LOG.runner.
#      SETTLE        quiet seconds after the banner before finishing (default 2)
#      AXV_PARSE     marker parser (default tests/boot/axv_parse.py)
#      SMOKE_HARNESS=1  exec tests/boot/axv-test tests/boot/cases/boot-smoke.case instead
set -u

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
ISO="${ISO:-$ROOT/build/axiovarn.iso}"
TIMEOUT=60 LOG="" CHECK_ONLY=""
BANNER="Axiovarn kernel booted"
RUN_QEMU="${RUN_QEMU:-$ROOT/scripts/run-qemu.sh}"
RUN_QEMU_ARGS="${RUN_QEMU_ARGS:-}"
SETTLE="${SETTLE:-2}"
AXV_PARSE="${AXV_PARSE:-$ROOT/tests/boot/axv_parse.py}"

while getopts "i:t:l:b:c:" o; do
  case $o in
    i) ISO=$OPTARG ;; t) TIMEOUT=$OPTARG ;; l) LOG=$OPTARG ;;
    b) BANNER=$OPTARG ;; c) CHECK_ONLY=$OPTARG ;;
    *) sed -n '2,19p' "$0"; exit 1 ;;
  esac
done

# Opt-in handoff to L08's harness once it exists (SMOKE_HARNESS=1). Standalone stays the default.
if [ "${SMOKE_HARNESS:-0}" = 1 ]; then
  H="$ROOT/tests/boot/axv-test"; C="$ROOT/tests/boot/cases/boot-smoke.case"
  if [ -x "$H" ] && [ -r "$C" ]; then exec "$H" "$C"; fi
  echo "smoke: SMOKE_HARNESS=1 but $H or $C missing" >&2; exit 1
fi

has_banner() { grep -aqF -- "$BANNER" "$1"; }

# final verdict on a finished log; returns 0/1
verdict() {
  local f=$1
  if ! has_banner "$f"; then echo "smoke: FAIL banner '$BANNER' not in serial log"; return 1; fi
  if grep -aqF 'AXV-TEST ' "$f"; then
    if [ -r "$AXV_PARSE" ]; then
      if ! python3 -I "$AXV_PARSE" "$f"; then echo "smoke: FAIL AXV-TEST markers rejected by axv_parse.py"; return 1; fi
    else
      echo "smoke: FAIL log has AXV-TEST markers but $AXV_PARSE is missing; not judging them"; return 1
    fi
  fi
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

# W04 interface: run-qemu.sh --iso F --headless --serial-file LOG (QEMU writes LOG itself).
# shellcheck disable=SC2086
setsid "$RUN_QEMU" --iso "$ISO" --headless --serial-file "$LOG" $RUN_QEMU_ARGS >"$LOG.runner" 2>&1 &
PID=$!
# shellcheck disable=SC2329  # invoked through the EXIT trap below
cleanup() { kill -TERM -- "-$PID" 2>/dev/null; sleep 0.3; kill -KILL -- "-$PID" 2>/dev/null; }
trap cleanup EXIT

start=$SECONDS lastsize=-1 quiet_since=$SECONDS
while kill -0 "$PID" 2>/dev/null; do
  size=$(stat -c %s "$LOG")
  [ "$size" != "$lastsize" ] && { lastsize=$size; quiet_since=$SECONDS; }
  # banner seen and output quiet for SETTLE s: stop QEMU and judge
  if has_banner "$LOG" && [ $((SECONDS - quiet_since)) -ge "$SETTLE" ]; then break; fi
  if [ $((SECONDS - start)) -ge "$TIMEOUT" ]; then
    echo "smoke: TIMEOUT after ${TIMEOUT}s without banner (log: $LOG)"
    tail -n 5 "$LOG" | sed 's/^/smoke: log| /'
    exit 2
  fi
  sleep 0.5
done

echo "smoke: log: $LOG"
verdict "$LOG"; rc=$?
[ $rc -ne 0 ] && { tail -n 5 "$LOG" | sed 's/^/smoke: log| /'; tail -n 5 "$LOG.runner" | sed 's/^/smoke: runner| /'; }
exit $rc
