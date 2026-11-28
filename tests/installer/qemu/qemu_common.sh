# SPDX-License-Identifier: MIT
# tests/installer/qemu/qemu_common.sh: shared helper for the installer QEMU boot tests
# (T038: UEFI test by L09-W06, BIOS test by L09-W07). SOURCE this file; sourcing has no side effects.
# Image FILES only. Never a block device. No sudo, no GUI, no /tmp, no core-dumping signals.
#
#   qc_need_tool NAME            fail loudly (exit 70) if NAME is not on PATH. A missing tool is never a skip.
#   qc_need_file PATH WHAT       fail loudly (exit 70) if PATH is not a regular file (firmware, kernel).
#   qc_scratch_new               private mktemp -d under $AXV_SCRATCH, else $AXIOVARN_SCRATCH, else ~/.cache/axiovarn/scratch; sets QC_SCRATCH;
#                                installs an EXIT trap that removes only that directory.
#   qc_run IMG LOG TIMEOUT [extra qemu args...]
#                                boot IMG on virtio-blk with -display none, isa-debug-exit (iobase 0xf4), serial to
#                                LOG, -no-reboot, under `timeout -s TERM -k 5` (TERM first, KILL only if QEMU ignores it). Returns QEMU's REAL exit status (also in
#                                QC_RC). 33 = guest pass, 35 = guest fail, 124 = timeout. Firmware flags (OVMF
#                                pflash for UEFI, nothing for SeaBIOS) are extra args given by the caller.
#   qc_expect_exit WANT GOT      0 only if GOT == WANT. 124 (timeout) is a FAIL, never a skip.
#   qc_expect_not_exit BAD GOT   0 only if GOT != BAD and GOT is not 124 (a hang is not a clean negative control).
#   qc_log_has LOG REGEX         0 if the serial log matches REGEX.

QC_ID=${QC_ID:-L09-W06}
QC_BASE=${QC_BASE:-${AXV_SCRATCH:-${AXIOVARN_SCRATCH:-$HOME/.cache/axiovarn/scratch}}}
QEMU=${QEMU:-qemu-system-x86_64}
QC_SCRATCH=
QC_RC=
QC_ACCEL=

qc_die() { echo "qemu_common: $*" >&2; exit "${QC_DIE_RC:-70}"; }

qc_need_tool() { command -v "$1" >/dev/null 2>&1 || qc_die "MISSING TOOL: $1 (this is a failure, not a skip)"; }

qc_need_file() { [ -f "$1" ] && [ ! -L "$1" ] || qc_die "MISSING FILE: $1 ($2) (this is a failure, not a skip)"; }

qc_scratch_new() {
  mkdir -p "$QC_BASE" || qc_die "cannot create $QC_BASE"
  QC_SCRATCH=$(mktemp -d -p "$QC_BASE" run.XXXXXX) || qc_die "mktemp failed"
  case $(realpath -m -- "$QC_SCRATCH") in /tmp/*|/dev/*|/proc/*|/sys/*) qc_die "scratch must not be under /tmp or a device path: $QC_SCRATCH";; esac
  # shellcheck disable=SC2064
  trap "rm -rf -- '$QC_SCRATCH'" EXIT
}

# Refuse anything that is not a plain image file under a scratch/cache path.
qc__check_img() {
  local r; r=$(realpath -m -- "$1") || qc_die "cannot resolve $1"
  case $r in /dev|/dev/*|/proc/*|/sys/*|/tmp/*) qc_die "refusing path $1 (resolves to $r)";; esac
  [ -f "$r" ] && [ ! -b "$r" ] && [ ! -c "$r" ] || qc_die "image must be a regular file: $1"
  case $2 in *,*) qc_die "comma in path would inject qemu options: $2";; esac
}

qc_run() {
  local img=$1 log=$2 to=$3; shift 3
  qc__check_img "$img" "$img"
  case $(realpath -m -- "$log") in /tmp/*|/dev/*|/proc/*|/sys/*) qc_die "serial log must not be under /tmp or a device path: $log";; esac
  case $log in *,*) qc_die "comma in log path";; esac
  case $to in ''|*[!0-9]*) qc_die "timeout must be whole seconds: $to";; esac
  local machine=q35,accel=tcg cpu=max
  QC_ACCEL=tcg
  if [ -c /dev/kvm ] && [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    QC_ACCEL=kvm
    machine=q35,accel=kvm,kernel_irqchip=split cpu=host   # same UEFI-stall workaround as scripts/run-qemu.sh
  fi
  : > "$log"
  local rc=0
  ( timeout -s TERM -k 5 "$to" "$QEMU" -machine "$machine" -cpu "$cpu" -m 256M -smp 1 \
    -display none -no-reboot -monitor none \
    -serial "file:$log" \
    -nic none -device isa-debug-exit,iobase=0xf4,iosize=4 \
    -drive "if=none,id=ax0,format=raw,file=$img" -device virtio-blk-pci,drive=ax0 \
    "$@" </dev/null >/dev/null 2>"$log.qemu-stderr"; exit $? ) 2>/dev/null || rc=$?  # subshell hides bash'"'"'s "Killed" job message
  # timeout -s KILL reports the kill as 137; QEMU is never SIGKILLed by anything else here, so call it a timeout.
  [ "$rc" = 137 ] && rc=124
  QC_RC=$rc
  return "$rc"
}

qc_expect_exit() { # WANT GOT
  [ "$2" = "$1" ] && return 0
  echo "FAIL: expected exit $1, got $2" >&2; [ "$2" = 124 ] && echo "      (124 = timeout: a hang is a FAIL)" >&2
  return 1
}

qc_expect_not_exit() { # BAD GOT
  if [ "$2" = "$1" ]; then echo "FAIL: got $1 but the negative control must not" >&2; return 1; fi
  if [ "$2" = 124 ]; then echo "FAIL: negative control timed out (124); need a real boot failure, not a hang" >&2; return 1; fi
  return 0
}

# qc_result NAME MODE RC LOG REASON [KEY=VAL...]: the one result line W09's runner reads (REASON: no spaces).
# accel=kvm|tcg comes from the last qc_run. Extra KEY=VAL words are appended.
qc_result() {
  local name=$1 mode=$2 rc=$3 log=$4 reason=$5; shift 5
  echo "QEMU-RESULT name=$name mode=$mode qemu_rc=$rc log=$log reason=$reason accel=${QC_ACCEL:-unknown}${1:+ $*}"
}

# qc_check_suites LOG: STRICT BY DEFAULT. Any `AXV-TEST END <suite> pass=P fail=N ...` with N>0 for ANY suite, or any
# `AXV-TEST FAIL` line, makes this return 1 (printing each offender). The guest exit code (33) comes only from the
# boot suite, so without this a failing suite would pass the installer test for free.
# AX_STRICT_SUITES=0 is an explicit opt-out: prints a loud WARN and returns 0. Never silent.
qc_check_suites() {
  local log=$1 bad_end bad_fail
  bad_end=$(grep -aE 'AXV-TEST END [A-Za-z0-9_.-]+ .*fail=[1-9][0-9]*' "$log" || true)
  bad_fail=$(grep -a 'AXV-TEST FAIL' "$log" || true)
  [ -z "$bad_end$bad_fail" ] && return 0
  local sev=FAIL; [ "${AX_STRICT_SUITES:-1}" = 0 ] && sev=WARN
  { echo "$sev kernel suites report failures (guest exit code alone would not show this):"
    [ -n "$bad_end" ] && printf '%s\n' "$bad_end" | sed 's/^/  /'
    [ -n "$bad_fail" ] && printf '%s\n' "$bad_fail" | sed 's/^/  /'
    [ "$sev" = WARN ] && echo "WARN ############ AX_STRICT_SUITES=0: failing suites IGNORED on request ############"
  } >&2
  [ "$sev" = WARN ] && return 0
  return 1
}

qc_log_has() { grep -Eq -- "$2" "$1"; }
