#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# tests/boot/power-q35-run.sh - T031 slice A QEMU evidence runner: ACPI shutdown, reboot, power button (L01-W09).
# usage: power-q35-run.sh MODE [ISO]      (ISO default: $AXV_ISO, else build/test/axiovarn.iso = `make test-iso`)
# Settings (memory, smp, firmware, timeout) come from tests/boot/power/power-q35.case.manual. headless
# (-display none via run.sh), no isa-debug-exit: the QEMU exit status itself is part of the evidence.
# Scratch: a private mktemp -d under ${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}; the trap removes only that dir.
# QMP: run.sh's own socket (private 0700 mktemp dir, path in $AXV_RUN_DIR/qmp.path, removed by run.sh).
# AXV_LOG_OUT=file copies the serial log (and file.cmdline the QEMU command line). AXV_KEEP=1 keeps the dir.
#
# GUEST CONTRACT (the selftest, built with -DAX_BOOT_TEST and the test mode; lines on COM1, CRLF tolerated):
#   every boot:  `power: boot counter N`  N = byte kept in state that survives a system reset (CMOS NVRAM)
#   shutdown:    `power: shutdown requested` right before ax_power_off(); then `power: shutdown did not power off` if it returns
#   reboot:      boot 1 prints `power: reboot requested` then ax_power_reboot(); `power: reboot did not reset` if it returns;
#                boot 2 (counter > 1) prints `power: second boot seen, shutting down` and calls ax_power_off()
#   button:      `power: ready for button` once the handler is armed; the handler/poll prints `power: button event`;
#                then the guest MAY call ax_power_off() (the real ax_power_button_start() handler only prints)
# MODES, what counts as PASS (each also needs: no `power: ... did not ...` line, and not a QEMU timeout):
#   shutdown          QEMU exits 0 BY ITSELF after the marker (PM1 write caused it)
#   shutdown-control  same ISO with `-no-shutdown`: QEMU must NOT exit; QMP query-status says "shutdown"; then quit via QMP
#   reboot            run.sh default -no-reboot: QEMU exits 0 after the reset, exactly ONE boot counter line (no 2nd boot)
#   reboot-counter    `-action reboot=reset`: two boot counter lines, the 2nd larger than the 1st, QEMU exits 0 (guest shutdown)
#   button            wait for `ready for button`, QMP system_powerdown, log shows `button event`; the guest may power off
#                     itself or keep running (then QMP quit ends it); QEMU exit status 0 either way
#   button-control    no system_powerdown sent: after 8 s there must be NO `button event`; then quit via QMP
# Fail fast: no `power: ` line within 20 s of the kernel banner => exit 1 "ISO has no power selftest".
# Exit: 0 pass, 1 fail, 2 usage / ISO missing / case file missing.
set -euo pipefail
here=$(dirname -- "$(realpath -- "$0")")
mode=${1:-}
case $mode in shutdown|shutdown-control|reboot|reboot-counter|button|button-control) ;;
  *) echo "usage: power-q35-run.sh shutdown|shutdown-control|reboot|reboot-counter|button|button-control [ISO]" >&2; exit 2 ;; esac
iso=${2:-${AXV_ISO:-$here/../../build/test/axiovarn.iso}}
if [ ! -f "$iso" ]; then
  echo "power-q35-run: ISO not found: $iso" >&2
  echo "power-q35-run: build the boot-test ISO with the power selftest first: make test-iso (writes build/test/axiovarn.iso), or pass the ISO path / set AXV_ISO" >&2
  exit 2
fi
casef=$here/power/power-q35.case.manual
[ -f "$casef" ] || { echo "power-q35-run: missing $casef" >&2; exit 2; }
ck() { sed -n "s/^$1=//p" "$casef" | head -n1; }
mem=$(ck memory); smp=$(ck smp); fw=$(ck firmware); to=$(ck timeout)
cache=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p -- "$cache"
base=$(mktemp -d "$cache/power-q35.XXXXXX")
qpid=
# shellcheck disable=SC2329  # invoked indirectly: installed with `trap cleanup EXIT INT TERM` below
cleanup() {
  [ -n "$qpid" ] && kill -TERM "$qpid" 2>/dev/null || true
  [ "${AXV_KEEP:-0}" = 1 ] && { echo "power-q35-run: keeping $base" >&2; return 0; }
  rm -rf -- "$base"
}
trap cleanup EXIT INT TERM
export AXV_RUN_DIR=$base/run TMPDIR=$base
mkdir -p -- "$AXV_RUN_DIR"
log=$AXV_RUN_DIR/serial.log
extra=()
case $mode in
  shutdown-control) extra=(-no-shutdown) ;;
  reboot-counter)   extra=(-action reboot=reset) ;;   # later -action overrides run.sh's -no-reboot (checked on QEMU 11.1.2)
esac
clean() { tr -d '\r' 2>/dev/null <"$log" || true; }
has() { clean | grep -q -- "$1"; }
waitfor() {   # waitfor PATTERN SECONDS: 0 when seen, 1 on timeout or QEMU gone without it
  local i
  for ((i = 0; i < $2; i++)); do
    has "$1" && return 0
    kill -0 "$qpid" 2>/dev/null || { has "$1"; return; }
    sleep 1
  done
  return 1
}
fail() { echo "FAIL power.$mode: $*"; verdict=1; }
verdict=0 rc=0
timeout "${to:-90}" "$here/run.sh" --iso "$iso" --memory "${mem:-512M}" --smp "${smp:-1}" --firmware "${fw:-uefi}" -- "${extra[@]}" &
qpid=$!
qmp() { python3 -I "$here/power/qmp_ctl.py" "$(cat "$AXV_RUN_DIR/qmp.path")" "$@"; }

# fail fast: the selftest prints its first `power:` line right after the banner
seen=0
while kill -0 "$qpid" 2>/dev/null; do
  has 'power: ' && break
  if has 'Axiovarn kernel booted'; then seen=$((seen + 1)); else seen=0; fi
  if [ "$seen" -ge 20 ]; then
    fail "no 'power: ' line 20 s after the kernel banner: this ISO has no power selftest (built without AX_BOOT_TEST or the power test mode)"
    kill -TERM "$qpid" 2>/dev/null || true
    break
  fi
  sleep 1
done

if [ "$verdict" = 0 ]; then
  case $mode in
    shutdown|reboot|reboot-counter) wait "$qpid" || rc=$?; qpid= ;;
    shutdown-control)
      waitfor 'power: shutdown requested' 40 || fail "marker 'power: shutdown requested' never appeared"
      sleep 5
      if kill -0 "$qpid" 2>/dev/null; then
        st=$(qmp query-status 2>&1 | head -n1); echo "query-status: $st"
        case $st in *'"status": "shutdown"'*) ;; *) fail "QEMU alive but status is not shutdown: $st" ;; esac
        qmp quit >/dev/null 2>&1 || true
      else
        fail "QEMU exited although -no-shutdown was given: the control does not prove the PM1 write caused the exit"
      fi
      wait "$qpid" || true; qpid= ;;
    button)
      waitfor 'power: ready for button' 40 || fail "guest never printed 'power: ready for button'"
      if [ "$verdict" = 0 ]; then
        qmp system_powerdown | head -n1 || fail "QMP system_powerdown failed"
        # The guest may power itself off after the event (QEMU then exits 0 by itself) or just keep running
        # (the real ax_power_button_start() handler only prints): wait for the event line, give the guest
        # 3 s to end the run, and otherwise end it with QMP quit (exit 0).
        waitfor 'power: button event' 20 || fail "no 'power: button event' within 20 s of system_powerdown"
        for _ in 1 2 3; do kill -0 "$qpid" 2>/dev/null || break; sleep 1; done
        kill -0 "$qpid" 2>/dev/null && { qmp quit >/dev/null 2>&1 || true; }
        wait "$qpid" || rc=$?; qpid=
      fi ;;
    button-control)
      waitfor 'power: ready for button' 40 || fail "guest never printed 'power: ready for button'"
      sleep 8
      kill -0 "$qpid" 2>/dev/null && { qmp quit >/dev/null 2>&1 || true; }
      wait "$qpid" || true; qpid= ;;
  esac
fi
[ -n "$qpid" ] && { wait "$qpid" || rc=$?; qpid=; }

# evidence
[ -n "${AXV_LOG_OUT:-}" ] && [ -f "$log" ] && cp -- "$log" "$AXV_LOG_OUT"
[ -n "${AXV_LOG_OUT:-}" ] && [ -f "$AXV_RUN_DIR/qemu.cmdline" ] && cp -- "$AXV_RUN_DIR/qemu.cmdline" "$AXV_LOG_OUT.cmdline"
clean | grep -E 'power:|Axiovarn kernel booted' || true
echo "qemu exit status: $rc (timeout 124 = guest never ended the run)"
if [ "$verdict" = 0 ]; then
  clean | grep -qE 'power: .* did not ' && fail "guest reported a power action that did not take effect"
  nb=$(clean | grep -c 'power: boot counter' || true)
  case $mode in
    shutdown) [ "$rc" = 0 ] || fail "QEMU exit status $rc, expected 0 (PM1 write ends the VM)"
              has 'power: shutdown requested' || fail "no 'power: shutdown requested' marker" ;;
    reboot)   [ "$rc" = 0 ] || fail "QEMU exit status $rc, expected 0 (-no-reboot exit after the reset)"
              has 'power: reboot requested' || fail "no 'power: reboot requested' marker"
              [ "$nb" = 1 ] || fail "expected exactly 1 boot counter line (-no-reboot stops at the reset), got $nb" ;;
    reboot-counter)
              [ "$rc" = 0 ] || fail "QEMU exit status $rc, expected 0"
              [ "$nb" = 2 ] || fail "expected 2 boot counter lines (a reset happened), got $nb"
              mapfile -t c < <(clean | sed -n 's/^power: boot counter \([0-9]*\).*/\1/p')
              [ "${#c[@]}" = 2 ] && [ "${c[1]}" -gt "${c[0]}" ] || fail "boot counter did not increase across the reset: ${c[*]:-none}" ;;
    button)   [ "$rc" = 0 ] || fail "QEMU exit status $rc, expected 0 after the button event"
              has 'power: button event' || fail "log shows no 'power: button event' after system_powerdown" ;;
    button-control)
              has 'power: button event' && fail "'button event' seen without system_powerdown (control broken)" ;;
  esac
fi
[ "$verdict" = 0 ] && echo "PASS power.$mode"
exit "$verdict"
