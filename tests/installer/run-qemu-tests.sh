#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# tests/installer/run-qemu-tests.sh: QEMU runner for the T015 installer tests. Owner: L09-W09.
#
# Every result line carries an evidence label:
#   HOST-ONLY   checked on the host without booting any guest (path guards, fake disk
#               handling, timeout and kill machinery tested against a stub, not QEMU)
#   QEMU        a guest was booted, serial log kept at the path printed on the line
#   SKIP        not run, with the reason. A SKIP is never a pass.
# With no bootable image the QEMU stage is SKIPPED and the run says so. A QEMU pass is
# only printed when QEMU really ran, the guest exited 33 (isa-debug-exit 0x10) and the
# serial log has an 'AXV-TEST END installer' line and no 'AXV-TEST FAIL' line.
#
# Invariants: INV-40 (no real block device opened, guard refuses non-regular or out of scratch
# paths), INV-41 (labels, QEMU lines cite the serial log path).
# Note for the INV-40 static grep: the strings /dev/nvme0n1 and /dev/sda below are NEGATIVE
# test inputs to the guard (realpath only), never opened. /dev/kvm is a char device, not a disk.
#
# Safety: fake disks are regular files under the scratch dir only. Any path that resolves
# into /dev, /proc, /sys, a symlink out of scratch, a directory or a non-regular file is
# refused before QEMU sees it. This script never opens /dev/nvme*, /dev/sd* or any block
# device. QEMU always gets -display none. Processes are stopped with SIGTERM then SIGKILL,
# never with a core-dumping signal.
#
# Env: QEMU [qemu-system-x86_64]  ISO [build/axiovarn.iso]  TIMEOUT [60] seconds per guest
#      MKFAKEDISK [tools/installer/mkfakedisk] (W02, `create --preset P --out DIR`, `verify IMG`)
#      MKFAKEDISK_ARGS (extra create args, whitespace split)
#      SCRATCH_CAP_MB [1024] cap for this worker's scratch  KEEP_SCRATCH=1 to keep it
#      OVMF_CODE [/usr/share/edk2/x64/OVMF_CODE.4m.fd]  OVMF_VARS [.../OVMF_VARS.4m.fd]
set -u
cd "$(dirname "$0")/../.." || exit 70

QEMU=${QEMU:-qemu-system-x86_64}
ISO=${ISO:-build/axiovarn.iso}
TIMEOUT=${TIMEOUT:-60}
MKFAKEDISK=${MKFAKEDISK:-tools/installer/mkfakedisk}
SCRATCH_CAP_MB=${SCRATCH_CAP_MB:-1024}
OVMF_CODE=${OVMF_CODE:-/usr/share/edk2/x64/OVMF_CODE.4m.fd}
OVMF_VARS=${OVMF_VARS:-/usr/share/edk2/x64/OVMF_VARS.4m.fd}
ROOT=${AXIOVARN_SCRATCH:-$HOME/.cache/axiovarn/scratch}

pass=0 fail=0 skip=0
res() { # label status name detail
  printf '%-9s %-4s %s%s\n' "$1" "$2" "$3" "${4:+ ($4)}"
  case $2 in PASS) pass=$((pass+1));; FAIL) fail=$((fail+1));; *) skip=$((skip+1));; esac
}

rp() { realpath -m -- "$1" 2>/dev/null; }

mkdir -p -- "$ROOT" || { echo "cannot create $ROOT" >&2; exit 70; }
SCR=$(mktemp -d -p "$ROOT" run.XXXXXX) || exit 70
SCR=$(rp "$SCR")
pids=()
cleanup() {
  local p
  for p in "${pids[@]+"${pids[@]}"}"; do
    kill -TERM "$p" 2>/dev/null
  done
  sleep 0.2
  for p in "${pids[@]+"${pids[@]}"}"; do
    kill -0 "$p" 2>/dev/null && kill -KILL "$p" 2>/dev/null
  done
  [ "${KEEP_SCRATCH:-0}" = 1 ] || rm -rf -- "$SCR"
}
trap cleanup EXIT
trap 'exit 143' TERM
trap 'exit 130' INT

# Accept only a regular, non-symlink file whose real path is under the scratch dir.
check_fake_disk() { # path -> 0 ok, 1 refused (reason on stdout)
  local p=$1 r
  r=$(rp "$p") || { echo "unresolvable"; return 1; }
  case $r in /dev|/dev/*|/proc/*|/sys/*) echo "device path"; return 1;; esac
  case $r in "$SCR"/*) ;; *) echo "outside scratch"; return 1;; esac
  [ -L "$p" ] && { echo "symlink"; return 1; }
  [ -b "$r" ] || [ -c "$r" ] && { echo "device node"; return 1; }
  [ -d "$r" ] && { echo "directory"; return 1; }
  [ -f "$r" ] || { echo "not a regular file"; return 1; }
  return 0
}

scratch_mb() { du -sm -- "$SCR" 2>/dev/null | cut -f1; }
over_cap() { [ "$(( $(scratch_mb) ))" -gt "$SCRATCH_CAP_MB" ]; }

# Create presets with W02's mkfakedisk into dir $1. Images land at $1/NAME.img with NAME.json sidecars.
# Format: docs/installer/02-fake-disks.md. MKFAKEDISK_ARGS is whitespace split extra args.
make_presets() { # dir preset...
  local d=$1; shift
  local args=() pr
  for pr in "$@"; do args+=(--preset "$pr"); done
  mkdir -p -- "$d" && [ -x "$MKFAKEDISK" ] || return 1
  # shellcheck disable=SC2086
  "$MKFAKEDISK" create "${args[@]}" --out "$d" ${MKFAKEDISK_ARGS:-} >/dev/null 2>&1
}
sidecar_serial() { python3 -I -c 'import json,sys;print(json.load(open(sys.argv[1]))["serial"])' "$1"; }

# ---- stage 1: HOST-ONLY ------------------------------------------------------------
FD=$SCR/disks
if make_presets "$FD" win-linux-esp protected-other-os; then FAKE_KIND=mkfakedisk
else FAKE_KIND=failed; fi
good=$FD/win-linux-esp.img
prot=$FD/protected-other-os.img
res HOST-ONLY "$([ -f "$good" ] && [ -f "$prot" ] && echo PASS || echo FAIL)" "mkfakedisk created win-linux-esp and protected-other-os" "kind=$FAKE_KIND"
if "$MKFAKEDISK" verify "$good" >/dev/null 2>&1 && "$MKFAKEDISK" verify "$prot" >/dev/null 2>&1; then
  res HOST-ONLY PASS "mkfakedisk verify: fresh images unchanged"
else res HOST-ONLY FAIL "mkfakedisk verify: fresh images unchanged"; fi
# Negative control: a flipped byte in a copy must be caught, else verify proves nothing.
cp --sparse=always -- "$prot" "$FD/neg.img"; cp -- "${prot%.img}.json" "$FD/neg.json"
printf '\x5a' | dd of="$FD/neg.img" bs=1 seek=2097152 conv=notrunc status=none
"$MKFAKEDISK" verify "$FD/neg.img" >/dev/null 2>&1; vrc=$?
if [ "$vrc" = 1 ]; then res HOST-ONLY PASS "verify negative control detects a modified byte" "exit 1"
else res HOST-ONLY FAIL "verify negative control detects a modified byte" "exit $vrc"; fi
rm -f -- "$FD/neg.img" "$FD/neg.json"
if rg -q '"protected": *true' "${prot%.img}.json"; then res HOST-ONLY PASS "protected disk sidecar says protected:true"
else res HOST-ONLY FAIL "protected disk sidecar says protected:true"; fi

if check_fake_disk "$good" >/dev/null; then res HOST-ONLY PASS "guard accepts scratch regular file"
else res HOST-ONLY FAIL "guard accepts scratch regular file"; fi

# Guard must refuse these. Nothing here opens any of them, only realpath/stat style tests.
ln -s /dev/null "$SCR/link-to-dev"
ln -s "$good" "$SCR/link-to-good"
mkdir "$SCR/adir"
neg() { # name path
  local why
  if why=$(check_fake_disk "$2"); then res HOST-ONLY FAIL "guard refuses $1" "was accepted"
  else res HOST-ONLY PASS "guard refuses $1" "$why"; fi
}
neg "/dev/nvme0n1 by name"   /dev/nvme0n1
neg "/dev/sda by name"       /dev/sda
neg "symlink into /dev"      "$SCR/link-to-dev"
neg "symlink inside scratch" "$SCR/link-to-good"
neg "directory"              "$SCR/adir"
neg "path outside scratch"   "$HOME/.cache/axiovarn/not-scratch.img"
neg "dotdot escape"          "$SCR/../escape.img"
neg "missing file"           "$SCR/nope.img"

# Scratch cap check works.
if over_cap; then res HOST-ONLY FAIL "scratch under cap" "$(scratch_mb) MB > $SCRATCH_CAP_MB"
else res HOST-ONLY PASS "scratch under cap" "$(scratch_mb) MB of $SCRATCH_CAP_MB"; fi

# Kill machinery, tested against a stub process (NOT QEMU). Uses only SIGTERM and SIGKILL.
run_guarded() { # timeout cmd... ; returns 124 on timeout. Escalates TERM then KILL.
  local t=$1; shift
  "$@" & local p=$!; pids+=("$p")
  local i=0
  while kill -0 "$p" 2>/dev/null && [ "$i" -lt $((t*10)) ]; do sleep 0.1; i=$((i+1)); done
  if kill -0 "$p" 2>/dev/null; then
    kill -TERM "$p" 2>/dev/null; sleep 0.5
    kill -0 "$p" 2>/dev/null && kill -KILL "$p" 2>/dev/null
    wait "$p" 2>/dev/null; return 124
  fi
  wait "$p"; return $?
}
run_guarded 1 sleep 30; rc=$?
if [ "$rc" = 124 ] && ! kill -0 "${pids[-1]}" 2>/dev/null; then st=PASS; else st=FAIL; fi
res HOST-ONLY $st "timeout stops a hung stub with TERM/KILL" "rc=$rc"
# A stub that ignores SIGTERM must still die by SIGKILL.
run_guarded 1 bash -c 'trap "" TERM; while :; do sleep 0.1; done'; rc=$?
if [ "$rc" = 124 ] && ! kill -0 "${pids[-1]}" 2>/dev/null; then st=PASS; else st=FAIL; fi
res HOST-ONLY $st "SIGTERM-ignoring stub is SIGKILLed" "rc=$rc"

# ---- stage 2: QEMU -----------------------------------------------------------------
# INV-41: only a genuine QEMU may carry the QEMU label. A stub (QEMU=...) is labelled HOST-ONLY.
QL=QEMU
"$QEMU" --version 2>/dev/null | head -1 | grep -q '^QEMU emulator' || QL=HOST-ONLY
qemu_skip() { res QEMU SKIP "installer boot test" "$1"; }
if ! command -v "$QEMU" >/dev/null 2>&1; then qemu_skip "QEMU not found: $QEMU"
elif [ ! -f "$ISO" ]; then qemu_skip "no bootable image at $ISO (build with scripts/mkiso.sh). Nothing was booted, this is not a pass"
elif [ ! -f "$OVMF_CODE" ] || [ ! -f "$OVMF_VARS" ]; then qemu_skip "OVMF missing"
else
  disk=$good; pdisk=$prot
  for d in "$disk" "$pdisk"; do
    if why=$(check_fake_disk "$d"); then :; else res "$QL" FAIL "fake disk accepted by guard" "$d: $why"; disk=; fi
  done
  if [ -n "$disk" ]; then
    log=$SCR/serial.log
    vars=$SCR/ovmf-vars.fd; cp -- "$OVMF_VARS" "$vars"
    acc=tcg; cpu=max
    if [ -c /dev/kvm ] && [ -r /dev/kvm ] && [ -w /dev/kvm ] && { : </dev/kvm; } 2>/dev/null; then acc=kvm; cpu=host; fi
    before=$(sha256sum "$ISO" | cut -d' ' -f1)
    run_guarded "$TIMEOUT" "$QEMU" -machine q35 -accel "$acc" -cpu "$cpu" -m 512M -smp 2 -no-reboot \
      -drive "if=pflash,format=raw,unit=0,readonly=on,file=$OVMF_CODE" \
      -drive "if=pflash,format=raw,unit=1,file=$vars" \
      -drive "if=none,id=iso,format=raw,media=cdrom,readonly=on,file=$ISO" \
      -device ide-cd,drive=iso,bootindex=0 \
      -drive "if=none,id=fake0,format=raw,file=$disk" -device "virtio-blk-pci,drive=fake0,serial=$(sidecar_serial "${disk%.img}.json")" \
      -drive "if=none,id=fake1,format=raw,file=$pdisk" -device "virtio-blk-pci,drive=fake1,serial=$(sidecar_serial "${pdisk%.img}.json")" \
      -device isa-debug-exit,iobase=0xf4,iosize=0x04 \
      -serial "file:$log" -display none -monitor none </dev/null >/dev/null 2>&1
    rc=$?
    after=$(sha256sum "$ISO" | cut -d' ' -f1)
    [ "$before" = "$after" ] || res "$QL" FAIL "ISO unchanged" "hash differs"
    keep=$ROOT/last-serial.log; cp -- "$log" "$keep" 2>/dev/null
    # INV: the protected other-OS fake disk must be byte-identical after any run.
    if "$MKFAKEDISK" verify "$pdisk" >/dev/null 2>&1; then res "$QL" PASS "protected fake disk unchanged after guest run" "log $keep"
    else res "$QL" FAIL "protected fake disk unchanged after guest run" "verify failed, log $keep"; fi
    if [ "$rc" = 124 ]; then
      res "$QL" FAIL "installer guest" "timeout ${TIMEOUT}s, log $keep"
    elif [ "$rc" = 33 ] && grep -aq 'AXV-TEST END installer' "$log" && ! grep -aq 'AXV-TEST FAIL' "$log"; then
      res "$QL" PASS "installer guest" "exit 33, log $keep"
    elif [ "$rc" = 33 ]; then
      res "$QL" FAIL "installer guest" "exit 33 but no 'AXV-TEST END installer' or a FAIL line, log $keep"
    else
      res "$QL" FAIL "installer guest" "exit $rc (33 = pass), log $keep"
    fi
  fi
fi

echo "summary: pass=$pass fail=$fail skip=$skip (SKIP is not a pass)"
[ "$fail" = 0 ]
