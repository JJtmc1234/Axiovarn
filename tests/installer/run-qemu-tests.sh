#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# tests/installer/run-qemu-tests.sh: QEMU runner for the T015 installer tests. Owner: L09-W09.
#
# Every result line carries an evidence label:
#   HOST-ONLY   checked on the host without booting any guest (path guards, fake disk
#               handling, timeout and kill machinery tested against a stub, not QEMU)
#   QEMU        a guest was booted, serial log kept at the path printed on the line
#   SKIP        not run, with the reason. A SKIP is never a pass.
# Stage 2 runs tests/installer/qemu/run-*.sh (they build their own images), see the contract below.
# A QEMU label needs a real QEMU binary, qemu exit 33 for positives, not 33 for negative controls.
# Missing scripts or tools are FAIL, never SKIP. ISO_GUEST=path adds the older ISO guest test.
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
START_TS=$(date '+%Y-%m-%d %H:%M:%S')
res() { # label status name detail
  printf '%-9s %-4s %s%s\n' "$1" "$2" "$3" "${4:+ ($4)}"
  case $2 in PASS) pass=$((pass+1));; FAIL) fail=$((fail+1));; *) skip=$((skip+1));; esac
}

rp() { realpath -m -- "$1" 2>/dev/null; }

mkdir -p -- "$ROOT" || { echo "cannot create $ROOT" >&2; exit 70; }
SCR=$(mktemp -d -p "$ROOT" w09run.XXXXXX) || exit 70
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

# ---- stage 2: QEMU boot tests of the stage 1 installer image (T038) -----------------------
# Contract with tests/installer/qemu/run-*.sh (W06 UEFI, W07 BIOS). Each script builds its own image
# in scratch, boots it and prints one line per QEMU run:
#   QEMU-RESULT name=ID mode=positive|negative qemu_rc=N log=PATH reason=WORDS
# This runner does not trust the script exit code alone. It re-judges every line:
#   positive needs qemu_rc=33. negative needs qemu_rc != 33 plus a reason (rc 124 needs 'timeout' in it).
#   the log path must be under the scratch base (the file may already be removed by the script). each script needs >=1 positive and >=1 negative.
#   a script that exits non-zero, prints FAIL, or prints no result lines is a FAIL, never a pass.
# Missing scripts, missing tools (qemu, OVMF, mkimage, limine, kernel) are FAIL, not SKIP.
QL=QEMU
# INV-41: the QEMU label needs a compiled ELF binary that reports 'QEMU emulator version N'. A script stub is HOST-ONLY.
qbin=$(command -v "$QEMU" 2>/dev/null || true)
{ [ -n "$qbin" ] && [ "$(head -c4 -- "$qbin" 2>/dev/null | od -An -c | tr -d ' ')" = '177ELF' ] \
  && "$qbin" --version 2>/dev/null | head -1 | grep -Eq '^QEMU emulator version [0-9]'; } || QL=HOST-ONLY
QDIR=${QEMU_TEST_DIR:-tests/installer/qemu}
STAGE_TIMEOUT=${STAGE_TIMEOUT:-600}
REQUIRED_QEMU_SCRIPTS=${REQUIRED_QEMU_SCRIPTS:-"run-uefi.sh run-bios.sh"}

# judge FILE SCRIPT_RC NAME LABEL : reads QEMU-RESULT lines, prints one verdict line per run via res.
judge() {
  local f=$1 src=$2 name=$3 lab=$4 line k v id mode rc lg why npos=0 nneg=0 bad=0 lr
  while IFS= read -r line; do
    case $line in "QEMU-RESULT "*) ;; *) continue;; esac
    id='' mode='' rc='' lg='' why=''
    for k in ${line#QEMU-RESULT }; do
      v=${k#*=}
      case $k in name=*) id=$v;; mode=*) mode=$v;; qemu_rc=*) rc=$v;; log=*) lg=$v;; reason=*) why=$v;; esac
    done
    # reason may contain spaces: take everything after 'reason='
    case $line in *"reason="*) why=${line#*reason=};; esac
    if ! [[ $rc =~ ^[0-9]+$ ]]; then res "$lab" FAIL "$name/$id" "bad qemu_rc '$rc'"; bad=1; continue; fi
    # The scripts remove their scratch (and so the serial log) when they exit, so the log may be gone by
    # now. It must still be named, resolve under the scratch base, and not be a device or special path.
    lr=$(rp "$lg")
    if [ -z "$lg" ]; then res "$lab" FAIL "$name/$id" "no serial log path"; bad=1; continue; fi
    case $lr in "$ROOT"/*) ;; *) res "$lab" FAIL "$name/$id" "log outside scratch base: $lr"; bad=1; continue;; esac
    if [ -e "$lr" ] && [ ! -f "$lr" ]; then res "$lab" FAIL "$name/$id" "log is not a regular file: $lr"; bad=1; continue; fi
    case $mode in
      positive)
        npos=$((npos+1))
        if [ "$rc" = 33 ]; then res "$lab" PASS "$name/$id positive" "qemu exit 33, log $lg"
        else res "$lab" FAIL "$name/$id positive" "qemu exit $rc, expected 33, log $lg"; bad=1; fi;;
      negative)
        nneg=$((nneg+1))
        if [ "$rc" = 33 ]; then res "$lab" FAIL "$name/$id negative control" "exited 33, a corrupted image must not pass, log $lg"; bad=1
        elif [ -z "$why" ]; then res "$lab" FAIL "$name/$id negative control" "exit $rc but no reason stated, log $lg"; bad=1
        elif [ "$rc" = 124 ] && ! printf '%s' "$why" | grep -qi timeout; then
          res "$lab" FAIL "$name/$id negative control" "timed out without saying so, log $lg"; bad=1
        else res "$lab" PASS "$name/$id negative control" "qemu exit $rc (not 33), reason: $why, log $lg"; fi;;
      *) res "$lab" FAIL "$name/$id" "bad mode '$mode'"; bad=1;;
    esac
  done <"$f"
  [ "$npos" -ge 1 ] || { res "$lab" FAIL "$name" "no positive QEMU-RESULT line"; bad=1; }
  [ "$nneg" -ge 1 ] || { res "$lab" FAIL "$name" "no negative-control QEMU-RESULT line"; bad=1; }
  grep -q '^FAIL' "$f" && { res "$lab" FAIL "$name" "script printed a FAIL line"; bad=1; }
  [ "$src" = 0 ] || { res "$lab" FAIL "$name" "script exit $src"; bad=1; }
  return $bad
}

# Self test of the judge with canned lines (HOST-ONLY: proves the judging logic, not QEMU).
jself() { # label expect(pass|fail) lines...
  local lbl=$1 exp=$2 f=$SCR/jself.txt got; shift 2
  : >"$f"; printf '%s\n' "$@" >"$f"
  local save_p=$pass save_f=$fail save_s=$skip
  judge "$f" 0 jself selftest >/dev/null; got=$?
  pass=$save_p fail=$save_f skip=$save_s
  if { [ "$exp" = pass ] && [ "$got" = 0 ]; } || { [ "$exp" = fail ] && [ "$got" != 0 ]; }; then
    res HOST-ONLY PASS "judge: $lbl" "expected $exp"; else res HOST-ONLY FAIL "judge: $lbl" "expected $exp, got rc $got"; fi
}
: >"$SCR/l.log"
P="QEMU-RESULT name=a mode=positive qemu_rc=33 log=$SCR/l.log reason=ok"
N="QEMU-RESULT name=b mode=negative qemu_rc=1 log=$SCR/l.log reason=no_bootloader"
jself "good pair passes" pass "$P" "$N"
jself "positive rc 1 fails" fail "${P/qemu_rc=33/qemu_rc=1}" "$N"
jself "negative rc 33 fails" fail "$P" "${N/qemu_rc=1/qemu_rc=33}"
jself "negative without reason fails" fail "$P" "${N/ reason=no_bootloader/ reason=}"
jself "negative timeout without saying so fails" fail "$P" "${N/qemu_rc=1/qemu_rc=124}"
jself "negative timeout stated passes" pass "$P" "${N/qemu_rc=1/qemu_rc=124}_timeout"
jself "missing negative fails" fail "$P"
jself "missing positive fails" fail "$N"
jself "no lines fails" fail "nothing here"
jself "log outside scratch fails" fail "${P/log=$SCR\/l.log/log=/etc/hostname}" "$N"
jself "log path named but already removed passes (scripts clean up)" pass "${P/l.log/nope.log}" "$N"
jself "empty log path fails" fail "${P/log=$SCR\/l.log/log=}" "$N"

qfail=0
if ! command -v "$QEMU" >/dev/null 2>&1; then res "$QL" FAIL "QEMU stage" "QEMU not found: $QEMU"; qfail=1
elif [ ! -d "$QDIR" ]; then res "$QL" FAIL "QEMU stage" "no $QDIR (W06/W07 tests missing)"; qfail=1
else
  for need in $REQUIRED_QEMU_SCRIPTS; do
    [ -x "$QDIR/$need" ] || { res "$QL" FAIL "QEMU stage" "required test missing or not executable: $QDIR/$need"; qfail=1; }
  done
  # One shared boot-test kernel for every script: W06 reads KERNEL_ELF, W07 reads AXV_TEST_KERNEL.
  # A build failure is a loud FAIL. A caller may preset either variable to use a prebuilt kernel.
  if [ -z "${KERNEL_ELF:-${AXV_TEST_KERNEL:-}}" ]; then
    kb=$SCR/kbuild; mkdir -p "$kb"
    if BUILD="$kb" CFLAGS=-DAX_BOOT_TEST=1 bash scripts/build-kernel.sh >"$SCR/kbuild.log" 2>&1 && [ -f "$kb/kernel.elf" ]; then
      export KERNEL_ELF="$kb/kernel.elf" AXV_TEST_KERNEL="$kb/kernel.elf"
      res HOST-ONLY PASS "built shared boot-test kernel (AX_BOOT_TEST)" "$kb/kernel.elf"
    else
      res HOST-ONLY FAIL "built shared boot-test kernel" "build failed: $(tail -3 "$SCR/kbuild.log" | tr '\n' ' ')"; qfail=1
    fi
  else
    pk=${KERNEL_ELF:-${AXV_TEST_KERNEL:-}}; export KERNEL_ELF="$pk"; export AXV_TEST_KERNEL="$pk"
  fi
  for t in "$QDIR"/run-*.sh; do
    [ -x "$t" ] || continue
    tn=$(basename "$t" .sh); tabs=$(realpath -- "$t")
    out=$SCR/$tn.out; wd=$SCR/$tn; mkdir -p "$wd"
    # Child gets its own scratch dir inside ours, same base rules, same QEMU binary.
    ( cd "$wd" && ulimit -c 0 && AXV_SCRATCH="$wd" AXIOVARN_SCRATCH="$ROOT" QEMU="$QEMU" \
        exec "$tabs" ) </dev/null >"$out" 2>"$out.err" &
    cp_=$!; pids+=("$cp_")
    i=0; while kill -0 "$cp_" 2>/dev/null && [ "$i" -lt $((STAGE_TIMEOUT*10)) ]; do sleep 0.1; i=$((i+1)); done
    if kill -0 "$cp_" 2>/dev/null; then
      kill -TERM "$cp_" 2>/dev/null; sleep 1; kill -0 "$cp_" 2>/dev/null && kill -KILL "$cp_" 2>/dev/null
      wait "$cp_" 2>/dev/null; src=124; echo "FAIL timeout ${STAGE_TIMEOUT}s" >>"$out"
    else wait "$cp_"; src=$?; fi
    judge "$out" "$src" "$tn" "$QL" || qfail=1
    [ -s "$out.err" ] && echo "  stderr of $tn: $(head -c 300 "$out.err" | tr '\n' ' ')"
  done
fi

# Optional legacy ISO guest test, only when the caller names an ISO that exists. Absent ISO is not a SKIP.
if [ -n "${ISO_GUEST:-}" ] && [ -f "$ISO_GUEST" ] && [ -f "$OVMF_CODE" ] && [ -f "$OVMF_VARS" ]; then
  disk=$good; pdisk=$prot; log=$SCR/serial.log; vars=$SCR/ovmf-vars.fd; cp -- "$OVMF_VARS" "$vars"
  acc=tcg; cpu=max
  if [ -c /dev/kvm ] && [ -r /dev/kvm ] && [ -w /dev/kvm ] && { : </dev/kvm; } 2>/dev/null; then acc=kvm; cpu=host; fi
  run_guarded "$TIMEOUT" "$QEMU" -machine q35 -accel "$acc" -cpu "$cpu" -m 512M -smp 2 -no-reboot \
    -drive "if=pflash,format=raw,unit=0,readonly=on,file=$OVMF_CODE" -drive "if=pflash,format=raw,unit=1,file=$vars" \
    -drive "if=none,id=iso,format=raw,media=cdrom,readonly=on,file=$ISO_GUEST" -device ide-cd,drive=iso,bootindex=0 \
    -drive "if=none,id=fake0,format=raw,file=$disk" -device "virtio-blk-pci,drive=fake0,serial=$(sidecar_serial "${disk%.img}.json")" \
    -drive "if=none,id=fake1,format=raw,file=$pdisk" -device "virtio-blk-pci,drive=fake1,serial=$(sidecar_serial "${pdisk%.img}.json")" \
    -device isa-debug-exit,iobase=0xf4,iosize=0x04 -serial "file:$log" -display none -monitor none </dev/null >/dev/null 2>&1
  rc=$?; keep=$ROOT/w09-last-serial.log; cp -- "$log" "$keep" 2>/dev/null
  if [ "$rc" = 33 ] && grep -aq 'AXV-TEST END installer' "$log" && ! grep -aq 'AXV-TEST FAIL' "$log"; then
    res "$QL" PASS "ISO guest with fake disks" "exit 33, log $keep"; else res "$QL" FAIL "ISO guest with fake disks" "exit $rc, log $keep"; fi
  if "$MKFAKEDISK" verify "$pdisk" >/dev/null 2>&1; then res "$QL" PASS "protected fake disk unchanged after ISO guest"
  else res "$QL" FAIL "protected fake disk unchanged after ISO guest"; fi
fi

# ---- core dump check (Archie rule) ------------------------------------------------
# Entries since start. Ours = QEMU, limine, mtools, sgdisk, mkimage, or an exe under our scratch.
# Other sessions' dumps are shown but not attributed to this run.
if command -v coredumpctl >/dev/null 2>&1; then
  dumps=$(coredumpctl list --no-pager --since "$START_TS" 2>/dev/null | grep -vE '^(No coredumps|TIME)' | grep . || true)
  ours=$(printf '%s\n' "$dumps" | grep -E "qemu|limine|mcopy|mformat|mtools|sgdisk|mkimage|mkfakedisk|$ROOT" || true)
  if [ -n "$ours" ]; then res HOST-ONLY FAIL "no core dumps from this run" "$(printf '%s' "$ours" | head -3)"
  else res HOST-ONLY PASS "no core dumps from this run" "coredumpctl since $START_TS, $(printf '%s\n' "$dumps" | grep -c .) unrelated entries"; fi
else res HOST-ONLY FAIL "core dump check" "coredumpctl not available, not checked"; fi

[ "$qfail" = 0 ] || fail=$((fail+1))
echo "summary: pass=$pass fail=$fail skip=$skip (SKIP is not a pass)"
[ "$fail" = 0 ]
