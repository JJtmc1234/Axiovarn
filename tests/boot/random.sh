#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# T020 random boot test . Boots the AX_BOOT_TEST kernel in QEMU and judges the serial log.
# Uses the existing machinery only: `make test-iso` (build/test, -DAX_BOOT_TEST=1), scripts/run-qemu.sh
# (-display none always, isa-debug-exit). No new harness. Pass = QEMU status 33 AND the log checks below.
#
#   tests/boot/random.sh                 build test ISO, boot, judge     (evidence: run in QEMU with a log)
#   tests/boot/random.sh --check LOG   judge an existing log, no QEMU
# Run mode runs each accel in RANDOM_TEST_ACCELS (default: "tcg kvm" if /dev/kvm is usable, else "tcg"),
# one serial log each. An entry is ACCEL or ACCEL:CPU (e.g. tcg:qemu64, passed as `-- -cpu qemu64` to
# run-qemu.sh, which is not edited). The accel is only a label: the expected seed state is keyed to the
# `sources=` mask the kernel itself prints (see hw_check). This checks consistency with the trust policy,
# not that the entropy is good; see docs/RANDOM.md.
#
# Log contract with W03 (kernel/core/random_boot.c), one line, printed once during boot:
#   random: seed_state=<unseeded|weak|seeded> sources=0x<hex>   (hex = rng_hw_source_mask: bit 8 RDRAND, 9 RDSEED, 10 TSC jitter)
# Cases checked (AXV-TEST suite names are the kernel's; these are log checks made by this script):
#   - banner present, and the seed line comes after it (L06 rule)
#   - exactly one "random:" seed line, well formed
#   - seed_state is one of the three words (rng_seed_state 0/1/2)
#   - no AXV-TEST FAIL, no panic/fault text, and if the suite "random" has BEGIN it has END with fail=0
#   - QEMU status 33 (run mode only)
# Under QEMU "seeded" is reported as measured; docs/RANDOM.md says why that is not proof of trust.
# Exit: 0 pass, 1 fail, 2 usage/missing input.
set -u
ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
OUT_BASE=${RANDOM_TEST_OUT:-$HOME/.cache/axiovarn/rng-tests}
TIMEOUT=${RANDOM_TEST_TIMEOUT:-60}
TESTISO=${TEST_ISO:-$ROOT/build/test/axiovarn.iso}

strip() { sed -E 's/\x1b\[[0-9;?]*[A-Za-z]//g; s/\r//g' "$1" | tr -d '\000'; }

# hw_check SEEDLINE: seed state must agree with the sources mask the kernel itself reports.
# Policy (L16, TRUST_HV): RDRAND/RDSEED worked (mask bit 8 or 9) -> seeded; neither -> not seeded.
# Bit 10 (TSC jitter) alone never reaches seeded under a hypervisor (credited 0).
hw_check() {
  local st=$1 state mask m
  state=$(sed -E 's/^random: seed_state=([a-z]+) .*/\1/' <<<"$st"); mask=$(sed -E 's/.*sources=0x([0-9a-f]+)$/\1/' <<<"$st")
  m=$((16#$mask))
  if [ $(( (m >> 8) & 3 )) != 0 ]; then
    [ "$state" = seeded ] && { echo "random: PASS RDRAND/RDSEED reported (mask 0x$mask) and state is seeded"; return 0; }
    echo "random: FAIL mask 0x$mask says RDRAND/RDSEED worked but seed_state=$state"; return 1
  fi
  [ "$state" != seeded ] && { echo "random: PASS no RDRAND/RDSEED in mask 0x$mask and state is $state (not seeded)"; return 0; }
  echo "random: FAIL seed_state=seeded but mask 0x$mask has neither RDRAND nor RDSEED"; return 1
}

# judge LOG RC   (RC = qemu status or "-" when unknown)
judge() {
  local log=$1 rc=$2 txt n ok=1 st
  txt=$(strip "$log")
  n=$(printf '%s\n' "$txt" | grep -cE '^random: seed_state=')
  if [ "$n" != 1 ]; then echo "random: FAIL expected exactly one 'random: seed_state=' line, found $n"; ok=0
  else
    st=$(printf '%s\n' "$txt" | grep -E '^random: seed_state=')
    if printf '%s\n' "$st" | grep -qE '^random: seed_state=(unseeded|weak|seeded) sources=0x[0-9a-f]+$'; then
      echo "random: PASS seed line well formed: $st"
      hw_check "$st" || ok=0
    else echo "random: FAIL malformed seed line: $st"; ok=0; fi
  fi
  # L06: the seed line must come after the banner
  local bl sl
  bl=$(printf '%s\n' "$txt" | grep -n 'Axiovarn kernel booted' | head -1 | cut -d: -f1)
  sl=$(printf '%s\n' "$txt" | grep -nE '^random: seed_state=' | head -1 | cut -d: -f1)
  if [ -z "$bl" ]; then echo "random: FAIL banner 'Axiovarn kernel booted' not in log"; ok=0
  elif [ -n "$sl" ] && [ "$sl" -le "$bl" ]; then echo "random: FAIL seed line (log line $sl) is not after the banner (line $bl)"; ok=0; fi
  if printf '%s\n' "$txt" | grep -qE 'AXV-TEST FAIL'; then echo "random: FAIL log has AXV-TEST FAIL"; ok=0; fi
  if printf '%s\n' "$txt" | grep -qiE 'panic|SIGSEGV|SIGABRT|double fault|triple fault'; then echo "random: FAIL fault text in log"; ok=0; fi
  if printf '%s\n' "$txt" | grep -q '^AXV-TEST BEGIN random'; then
    printf '%s\n' "$txt" | grep -qE '^AXV-TEST END random pass=[0-9]+ fail=0 ' || { echo "random: FAIL suite random has no END with fail=0"; ok=0; }
  fi
  if [ "$rc" != "-" ] && [ "$rc" != 33 ]; then echo "random: FAIL qemu status $rc (33 = pass)"; ok=0; fi
  [ $ok = 1 ]
}

if [ "${1:-}" = --check ]; then
  [ -r "${2:-}" ] || { echo "random: cannot read log '${2:-}'" >&2; exit 2; }
  judge "$2" - && { echo "random: PASS (log only, QEMU not run by this invocation)"; exit 0; }
  echo "random: FAIL"; exit 1
fi
[ $# -eq 0 ] || { sed -n 2,14p "$0"; exit 2; }

mkdir -p "$OUT_BASE" || exit 2
OUT=$(mktemp -d -p "$OUT_BASE" boot.XXXXXX) || exit 2
trap '[ "${RANDOM_TEST_KEEP:-0}" = 1 ] || rm -rf "$OUT"' EXIT  # logs kept only with RANDOM_TEST_KEEP=1
( cd "$ROOT" && make test-iso ) || { echo "random: make test-iso failed" >&2; exit 2; }
[ -r "$TESTISO" ] || { echo "random: no test ISO at $TESTISO" >&2; exit 2; }
ACCELS=${RANDOM_TEST_ACCELS:-}
if [ -z "$ACCELS" ]; then if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then ACCELS="tcg tcg:qemu64 kvm"; else ACCELS="tcg tcg:qemu64"; fi; fi
allok=1
for spec in $ACCELS; do
  a=${spec%%:*}; cpu=; [ "$a" != "$spec" ] && cpu=${spec#*:}
  case $a in tcg) extra=(--no-kvm);; kvm) extra=();; *) echo "random: bad accel $a" >&2; exit 2;; esac
  [ -n "$cpu" ] && extra+=(-- -cpu "$cpu")
  tag=${spec//:/-}; LOG=$OUT/random-serial-$tag.log; rc=0
  timeout "$TIMEOUT" "$ROOT/scripts/run-qemu.sh" --iso "$TESTISO" --headless --serial-file "$LOG" "${extra[@]}" 2>"$LOG.runner" || rc=$?
  echo "random[$spec]: qemu status $rc, log $LOG"
  if judge "$LOG" "$rc"; then echo "random[$spec]: PASS (run in QEMU, log: $LOG (removed on exit unless RANDOM_TEST_KEEP=1))"
  else tail -n 8 "$LOG" | sed "s/^/random[$spec]: log| /"; echo "random[$spec]: FAIL"; allok=0; fi
done
[ $allok = 1 ] && exit 0 || exit 1
