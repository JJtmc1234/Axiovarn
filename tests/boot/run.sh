#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# tests/boot/run.sh - build and exec the QEMU command line for the Axiovarn boot tests.
# Owner: L08-W01. See agents/L08/T004-PLAN.md.
#
# Note: runs qemu as a child (not exec) so the QMP socket dir can be cleaned; signals are forwarded.
# usage: run.sh (--iso FILE | --kernel FILE) [options] [-- extra qemu args]
#   --iso FILE        boot FILE as a read-only cdrom (UEFI via OVMF)
#   --kernel FILE     pass FILE to qemu -kernel (read-only by nature)
#   --disk FILE       BIOS boot-sector image as read-only floppy (needs --firmware bios)
#   --firmware F      uefi (default, OVMF pflash) | bios (SeaBIOS, no pflash)
#   --accel A         kvm | tcg | auto (default auto: kvm if /dev/kvm is usable)
#   --irqchip M       kvm only: split (default, workaround, see AXV_IRQCHIP below) | on | off | default
#   --cpu MODEL       qemu -cpu value (env AXV_CPU); default host under kvm, max under tcg
#   --memory M        guest RAM, default 512M
#   --smp N           default 1
#   --debug-exit      add isa-debug-exit at port 0xf4 (guest exit code = (v<<1)|1)
#                     convention: guest writes 0x10 -> qemu exit 33 = success; 0x11 -> 35 = failure
#   --device NAME     attach a device preset (repeatable). Closed list: virtio-blk = private 8M zeroed raw image in
#                     $AXV_RUN_DIR, -drive ...,snapshot=on + virtio-blk-pci (host image is never modified).
#                     Unknown NAME -> exit 125 listing the allowed names.
#   --serial-input FILE --input-after MARKER [--input-delay-ms N]
#                     feed FILE (bytes) to the guest's COM1 once MARKER shows on serial (see serial_feed.py).
#                     COM1 becomes a private unix chardev socket (server, in the 0700 qmp dir, never /tmp,
#                     logfile= still writes $AXV_SERIAL_LOG). Status: $AXV_RUN_DIR/input.status. --input-after is required.
#                     --input-key-ms N (env AXV_INPUT_KEY_MS): one byte per write, N ms apart (default 0 = whole lines).
#   --serial-socket   COM1 as the private unix chardev socket with no feeder (for an external driver: expect
#                     sessions, typed input). Path recorded in $AXV_RUN_DIR/serial.path; logfile= still writes
#                     $AXV_SERIAL_LOG (BUFFERED by QEMU: read guest output from the socket, judge the log after exit).
#                     Env AXV_SERIAL_SOCKET=1. Connect early: output before a client connects is dropped on the socket.
#   --serial-wait     like --serial-socket but wait=on: QEMU does not start the guest until a client connects, so
#                     no early output is dropped. A client that never connects hangs the run until its supervisor
#                     timeout kills it (the caller must have one). Env AXV_SERIAL_WAIT=1. Not valid with --serial-input.
#   --dry-run         print the command line, do not start QEMU
# env (all optional if flags given; flags override env):
#   AXV_IMAGE         image path; *.iso cdrom, *.img --disk, otherwise -kernel
#   AXV_FIRMWARE      uefi|bios
#   AXV_IRQCHIP       kvm only (ignored under tcg). Default: split. `default` = QEMU's own default.
#                     WORKAROUND, NOT A FIX: with QEMU's in-kernel irqchip, UEFI boots of the test ISO
#                     sometimes hang with the Limine menu on screen and the firmware idle in HLT (about
#                     13% of runs, W05/L02/L08-W01 evidence). Hypothesis (unproven): a lost timer tick
#                     stops the menu countdown. kernel_irqchip=split removed it: 0/90 hangs vs 4/30 in an
#                     interleaved A/B. Revisit when the real cause is known or the ISO has `timeout: 0`.
#   AXV_SERIAL_INPUT (file) | AXV_SERIAL_INPUT_TEXT (bytes), AXV_INPUT_AFTER, AXV_INPUT_DELAY_MS   env forms of the --serial-input flags
#   AXV_ACCEL AXV_MEMORY AXV_SMP AXV_DEBUG_EXIT(0|1)   defaults for the flags above
#   AXV_RUN_DIR       per-run directory (default: fresh dir under ${XDG_CACHE_HOME:-~/.cache}/axiovarn/runs, never /tmp). VARS copy lives here.
#   AXV_SERIAL_LOG    serial output file (default $AXV_RUN_DIR/serial.log)
#   AXV_OVMF_CODE / AXV_OVMF_VARS   override firmware discovery (both, see firmware.sh)
#   AXV_QEMU          qemu binary (default qemu-system-x86_64)
# shellcheck disable=SC2054,SC2329  # SC2054: commas are QEMU option syntax; SC2329: functions are used via trap
set -euo pipefail

die() { echo "run.sh: $*" >&2; exit 125; }

iso='' kernel='' disk='' fwtype=${AXV_FIRMWARE:-uefi} cpu=${AXV_CPU:-} accel=${AXV_ACCEL:-auto} mem=${AXV_MEMORY:-512M} smp=${AXV_SMP:-1} dbgexit=${AXV_DEBUG_EXIT:-0} irqchip=${AXV_IRQCHIP:-split} dry=0 devices=() sinput=${AXV_SERIAL_INPUT:-} iafter=${AXV_INPUT_AFTER:-} idelay=${AXV_INPUT_DELAY_MS:-200} ikey=${AXV_INPUT_KEY_MS:-0} sinput_text=${AXV_SERIAL_INPUT_TEXT-__unset__} sersock=${AXV_SERIAL_SOCKET:-0} serwait=${AXV_SERIAL_WAIT:-0}
ALLOWED_DEVICES='virtio-blk'
# AXV_IMAGE (env-only mode, used by axv-test): *.iso -> cdrom, anything else -> -kernel
if [ -n "${AXV_IMAGE:-}" ]; then
  case $AXV_IMAGE in *.iso) iso=$AXV_IMAGE ;; *.img) disk=$AXV_IMAGE ;; *) kernel=$AXV_IMAGE ;; esac
fi
while [ $# -gt 0 ]; do
  case $1 in
    --iso) iso=${2:?}; kernel=''; disk=''; shift 2 ;;
    --kernel) kernel=${2:?}; iso=''; disk=''; shift 2 ;;
    --disk) disk=${2:?}; iso=''; kernel=''; shift 2 ;;
    --firmware) fwtype=${2:?}; shift 2 ;;
    --accel) accel=${2:?}; shift 2 ;;
    --cpu) cpu=${2:?}; shift 2 ;;
    --irqchip) irqchip=${2:?}; shift 2 ;;
    --memory) mem=${2:?}; shift 2 ;;
    --smp) smp=${2:?}; shift 2 ;;
    --device) devices+=("${2:?}"); shift 2 ;;
    --serial-socket) sersock=1; shift ;;
    --serial-wait) sersock=1; serwait=1; shift ;;
    --serial-input) sinput=${2:?}; shift 2 ;;
    --input-after) iafter=${2:?}; shift 2 ;;
    --input-key-ms) ikey=${2:?}; shift 2 ;;
    --input-delay-ms) idelay=${2:?}; shift 2 ;;
    --debug-exit) dbgexit=1; shift ;;
    --dry-run) dry=1; shift ;;
    --) shift; break ;;
    -h|--help) sed -n '3,54p' "$0"; exit 0 ;;
    *) die "unknown option: $1" ;;
  esac
done
extra=("$@")
for d in ${devices[@]+"${devices[@]}"}; do
  case " $ALLOWED_DEVICES " in *" $d "*) ;; *) die "unknown --device '$d'; allowed: $ALLOWED_DEVICES" ;; esac
done

if [ "$sinput_text" != __unset__ ] && [ -z "$sinput" ]; then
  sinput=__text__
fi
if [ -n "$sinput" ] && [ "$serwait" = 1 ]; then die "--serial-wait cannot be combined with --serial-input (the feeder connects on its own)"; fi
if [ -n "$sinput" ]; then
  [ -n "$iafter" ] || die "--serial-input needs --input-after MARKER (input is never sent blindly)"
  [ "$sinput" = __text__ ] || [ -f "$sinput" ] || die "not a regular file: $sinput"
  case $idelay in ''|*[!0-9]*) die "bad --input-delay-ms: $idelay" ;; esac
fi
[ -n "$iso$kernel$disk" ] || die "need --iso, --kernel or --disk (or AXV_IMAGE)"
img=${iso:-${kernel:-$disk}}
case $fwtype in uefi|bios) ;; *) die "bad --firmware: $fwtype (uefi|bios)" ;; esac
[ -n "$disk" ] && [ "$fwtype" = uefi ] && die "BIOS boot sector images need --firmware bios (OVMF/UEFI cannot boot raw $disk); for UEFI boot an ISO with --iso"
if [ -n "$kernel" ] && [ "$fwtype" = uefi ] && [ "$(head -c4 -- "$kernel" | od -An -c | tr -d ' ')" = '177ELF' ]; then
  die "--kernel $kernel is an ELF (multiboot) image: -kernel loads it only through SeaBIOS, OVMF/UEFI cannot boot it. Use --firmware bios, or boot an ISO with --iso under UEFI."
fi
[ -f "$img" ] || die "not a regular file: $img"
img=$(realpath -- "$img")
case $img in /dev/*) die "refusing device path: $img" ;; esac

case $accel in
  kvm|tcg) ;;
  auto) if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then accel=kvm; else accel=tcg; fi ;;
  *) die "bad --accel: $accel" ;;
esac
[ "$accel" = kvm ] && { [ -w /dev/kvm ] || die "kvm requested but /dev/kvm is not usable"; }

if [ -z "${AXV_RUN_DIR:-}" ]; then
  # /tmp is RAM-backed on Mother: default run dirs go under the user cache, never /tmp
  runs=${XDG_CACHE_HOME:-$HOME/.cache}/axiovarn/runs
  mkdir -p -- "$runs"
  AXV_RUN_DIR=$(mktemp -d "$runs/run.XXXXXX")
fi
mkdir -p -- "$AXV_RUN_DIR"
AXV_SERIAL_LOG=${AXV_SERIAL_LOG:-$AXV_RUN_DIR/serial.log}
if [ -n "$sinput" ] || [ "$sersock" = 1 ]; then
  case $AXV_SERIAL_LOG in *,*) die "serial log path must not contain a comma with --serial-input: $AXV_SERIAL_LOG" ;; esac
  if [ "$sinput" = __text__ ]; then
    printf '%s' "$sinput_text" > "$AXV_RUN_DIR/input.txt"
    sinput=$AXV_RUN_DIR/input.txt
  fi
fi

here=$(dirname -- "$(realpath -- "$0")")
code='' vars=''
if [ "$fwtype" = uefi ]; then
  # W11's firmware.sh picks OVMF CODE and makes the per-run VARS copy in $AXV_RUN_DIR
  [ -x "$here/firmware.sh" ] || die "missing $here/firmware.sh"
  export AXV_RUN_DIR
  fw=$("$here/firmware.sh" --env) || die "firmware.sh failed"
  eval "$fw"
  code=$AXV_OVMF_CODE
  vars=$AXV_OVMF_VARS
fi

# --- QMP socket: unix socket paths are limited to 107 bytes, run dirs can be longer,
# so the socket lives in a short private dir; its path is recorded in $AXV_RUN_DIR/qmp.path
# Never /tmp (RAM-backed on Mother): XDG_RUNTIME_DIR if usable, else a short dir in the user cache.
qmpbase=${XDG_RUNTIME_DIR:-}
case "$qmpbase" in /tmp|/tmp/*) qmpbase="";; esac
if [ -z "$qmpbase" ] || [ ! -d "$qmpbase" ] || [ ! -w "$qmpbase" ]; then
  qmpbase=${XDG_CACHE_HOME:-$HOME/.cache}/axiovarn
  mkdir -p -- "$qmpbase" || die "cannot create $qmpbase for the QMP socket"
fi
case "$qmpbase" in /tmp|/tmp/*) die "QMP socket dir must not be under /tmp (RAM-backed): $qmpbase";; esac  # e.g. XDG_CACHE_HOME=/tmp/x
qmpdir=$(mktemp -d "$qmpbase/axv.XXXXXX")
chmod 700 "$qmpdir"
[ "${#qmpdir}" -lt 90 ] || { rm -rf -- "$qmpdir"; die "QMP socket dir path too long (${#qmpdir} bytes): $qmpdir (set XDG_RUNTIME_DIR or XDG_CACHE_HOME shorter)"; }
[ "$dry" = 1 ] || printf '%s\n' "$qmpdir/qmp.sock" > "$AXV_RUN_DIR/qmp.path"
{ [ -n "$sinput" ] || [ "$sersock" = 1 ]; } && [ "$dry" != 1 ] && printf '%s\n' "$qmpdir/ser.sock" > "$AXV_RUN_DIR/serial.path"

# --- assemble
qemu=${AXV_QEMU:-qemu-system-x86_64}
machine=q35,accel=$accel
if [ "$accel" = kvm ] && [ "$irqchip" != default ]; then
  case $irqchip in on|off|split) ;; *) die "bad --irqchip: $irqchip (on|off|split|default)" ;; esac
  machine=$machine,kernel_irqchip=$irqchip
  echo "run.sh: WORKAROUND kernel_irqchip=$irqchip (UEFI menu-hang, cause unproven; see header; AXV_IRQCHIP=default disables)" >&2
fi
cmd=("$qemu" -machine "$machine" -m "$mem" -smp "$smp")
if [ -n "$cpu" ]; then cmd+=(-cpu "$cpu"); elif [ "$accel" = kvm ]; then cmd+=(-cpu host); else cmd+=(-cpu max); fi
if [ "$fwtype" = uefi ]; then
  cmd+=(-drive "if=pflash,format=raw,unit=0,readonly=on,file=$code"
        -drive "if=pflash,format=raw,unit=1,file=$vars")
fi
if [ -n "$sinput" ] || [ "$sersock" = 1 ]; then
  # COM1 = private unix server socket; logfile= keeps the usual serial log (same bytes as -serial file:)
  waitv=off; [ "$serwait" = 1 ] && waitv=on
  serial_args=(-chardev "socket,id=axvser,path=$qmpdir/ser.sock,server=on,wait=$waitv,logfile=$AXV_SERIAL_LOG" -serial chardev:axvser)
else
  serial_args=(-serial "file:$AXV_SERIAL_LOG")
fi
cmd+=(
  -display none -monitor none -no-reboot
  "${serial_args[@]}"
  -nic none
  -qmp "unix:$qmpdir/qmp.sock,server=on,wait=off"
  -d cpu_reset,guest_errors -D "$AXV_RUN_DIR/qemu.log"
)
if [ -n "$iso" ]; then
  cmd+=(-drive "if=none,id=boot,media=cdrom,format=raw,readonly=on,file=$img" -device "ide-cd,drive=boot,bootindex=0")
elif [ -n "$disk" ]; then
  # 512-byte BIOS boot-sector fixtures: SeaBIOS, floppy
  cmd+=(-drive "format=raw,file=$img,readonly=on,if=floppy")
else
  cmd+=(-kernel "$img")
fi
vdn=0
for d in ${devices[@]+"${devices[@]}"}; do
  case $d in
    virtio-blk)
      # private zero image inside the run dir (never /tmp, never a host path); snapshot=on keeps even that unmodified
      vdimg=$AXV_RUN_DIR/vd$vdn.img
      rm -f -- "$vdimg"; truncate -s 8M "$vdimg" || die "cannot create $vdimg"
      cmd+=(-drive "if=none,id=vd$vdn,file=$vdimg,format=raw,snapshot=on" -device "virtio-blk-pci,drive=vd$vdn") ;;
  esac
  vdn=$((vdn+1))
done
[ "$dbgexit" = 1 ] && cmd+=(-device "isa-debug-exit,iobase=0xf4,iosize=0x04")
cmd+=("${extra[@]}")

# --- guard (W10): mandatory. Interface assumed: guard.py -- <argv...> (exit 0 = allowed)
[ -f "$here/guard.py" ] || die "missing $here/guard.py, refusing to run unguarded"
python3 -I "$here/guard.py" -- "${cmd[@]}" || die "guard.py rejected the command line"

if [ "$dry" = 1 ]; then printf '%q ' "${cmd[@]}"; echo; rm -rf -- "$qmpdir"; exit 0; fi
printf '%q ' "${cmd[@]}" > "$AXV_RUN_DIR/qemu.cmdline"; echo >> "$AXV_RUN_DIR/qemu.cmdline"

# Not exec: we must remove $qmpdir afterwards. Signals are forwarded to qemu, and the
# exit status is qemu's.
qpid='' fpid=''
# NB: under set -e a failing command in an EXIT trap replaces the exit status (kill of an already
# exited feeder returns 1 and turned QEMU's 33 into 1): keep every command here from failing.
cleanup() {
  if [ -n "$fpid" ]; then kill "$fpid" 2>/dev/null || :; fi  # axv-lint: allow feeder may already have exited
  rm -rf -- "$qmpdir"
}
fwd() { [ -n "$qpid" ] && kill -"$1" "$qpid" 2>/dev/null; }
trap cleanup EXIT
trap 'fwd TERM' TERM
trap 'fwd INT' INT
trap 'fwd HUP' HUP
"${cmd[@]}" &
qpid=$!
if [ -n "$sinput" ]; then
  python3 -I "$here/serial_feed.py" --sock "$qmpdir/ser.sock" --log "$AXV_SERIAL_LOG" --after "$iafter" \
    --input "$sinput" --status "$AXV_RUN_DIR/input.status" --delay-ms "$idelay" --per-key-ms "$ikey" --connect-timeout "${AXV_INPUT_CONNECT_TIMEOUT:-30}" &
  fpid=$!
fi
rc=0
while :; do
  wait "$qpid" && rc=0 || rc=$?
  # wait returns >128 when interrupted by a trapped signal; loop until qemu is really gone
  kill -0 "$qpid" 2>/dev/null || break
done
# qemu exits 1 when it cannot start (bad option, unusable path, ...). A guest never causes
# that (isa-debug-exit gives odd codes >= 33), so with an empty serial log call it a harness error.
if [ "$rc" = 1 ] && [ ! -s "$AXV_SERIAL_LOG" ]; then
  echo "run.sh: qemu failed to start (exit 1, no serial output); harness error" >&2
  exit 125
fi
exit "$rc"
