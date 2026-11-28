#!/usr/bin/env bash
# tests/boot/run.sh - build and exec the QEMU command line for the Axiovarn boot tests.
# Owner: L08-W01. See agents/L08/T004-PLAN.md.
#
# usage: run.sh (--iso FILE | --kernel FILE) [options] [-- extra qemu args]
#   --iso FILE        boot FILE as a read-only cdrom (UEFI via OVMF)
#   --kernel FILE     pass FILE to qemu -kernel (read-only by nature)
#   --accel A         kvm | tcg | auto (default auto: kvm if /dev/kvm is usable)
#   --memory M        guest RAM, default 512M
#   --smp N           default 1
#   --debug-exit      add isa-debug-exit at port 0xf4 (guest exit code = (v<<1)|1)
#                     convention: guest writes 0x10 -> qemu exit 33 = success; 0x11 -> 35 = failure
#   --dry-run         print the command line, do not start QEMU
# env (all optional if flags given; flags override env):
#   AXV_IMAGE         image path; *.iso is a cdrom, otherwise -kernel
#   AXV_ACCEL AXV_MEMORY AXV_SMP AXV_DEBUG_EXIT(0|1)   defaults for the flags above
#   AXV_RUN_DIR       per-run directory (default: fresh mktemp dir). VARS copy lives here.
#   AXV_SERIAL_LOG    serial output file (default $AXV_RUN_DIR/serial.log)
#   AXV_OVMF_CODE / AXV_OVMF_VARS   override firmware discovery
#   AXV_QEMU          qemu binary (default qemu-system-x86_64)
set -euo pipefail

die() { echo "run.sh: $*" >&2; exit 125; }

iso= kernel= accel=${AXV_ACCEL:-auto} mem=${AXV_MEMORY:-512M} smp=${AXV_SMP:-1} dbgexit=${AXV_DEBUG_EXIT:-0} dry=0
# AXV_IMAGE (env-only mode, used by axv-test): *.iso -> cdrom, anything else -> -kernel
if [ -n "${AXV_IMAGE:-}" ]; then
  case $AXV_IMAGE in *.iso) iso=$AXV_IMAGE ;; *) kernel=$AXV_IMAGE ;; esac
fi
while [ $# -gt 0 ]; do
  case $1 in
    --iso) iso=${2:?}; kernel=; shift 2 ;;
    --kernel) kernel=${2:?}; iso=; shift 2 ;;
    --accel) accel=${2:?}; shift 2 ;;
    --memory) mem=${2:?}; shift 2 ;;
    --smp) smp=${2:?}; shift 2 ;;
    --debug-exit) dbgexit=1; shift ;;
    --dry-run) dry=1; shift ;;
    --) shift; break ;;
    -h|--help) sed -n '2,24p' "$0"; exit 0 ;;
    *) die "unknown option: $1" ;;
  esac
done
extra=("$@")

[ -n "$iso" ] && [ -n "$kernel" ] && die "give --iso or --kernel, not both"
[ -n "$iso$kernel" ] || die "need --iso FILE or --kernel FILE"
img=${iso:-$kernel}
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
  [ "$dry" = 1 ] && AXV_RUN_DIR=${TMPDIR:-/tmp}/axv-run-DRY || AXV_RUN_DIR=$(mktemp -d "${TMPDIR:-/tmp}/axv-run.XXXXXX")
fi
[ "$dry" = 1 ] || mkdir -p "$AXV_RUN_DIR"
AXV_SERIAL_LOG=${AXV_SERIAL_LOG:-$AXV_RUN_DIR/serial.log}

# --- firmware (OVMF, pflash). CODE is readonly; VARS is a private per-run copy.
code=${AXV_OVMF_CODE:-}
vars_src=${AXV_OVMF_VARS:-}
if [ -z "$code" ]; then
  for d in /usr/share/edk2/x64 /usr/share/edk2 /usr/share/OVMF /usr/share/edk2-ovmf/x64 /usr/share/qemu; do
    for c in OVMF_CODE.4m.fd OVMF_CODE_4M.fd OVMF_CODE.fd; do
      [ -f "$d/$c" ] || continue
      code=$d/$c
      for v in "${c/CODE/VARS}"; do [ -f "$d/$v" ] && vars_src=$d/$v; done
      break 2
    done
  done
fi
[ -f "$code" ] || die "OVMF CODE not found (set AXV_OVMF_CODE)"
[ -f "$vars_src" ] || die "OVMF VARS not found (set AXV_OVMF_VARS)"
vars=$AXV_RUN_DIR/OVMF_VARS.fd
[ "$dry" = 1 ] || cp -- "$vars_src" "$vars"

# --- assemble
qemu=${AXV_QEMU:-qemu-system-x86_64}
cmd=("$qemu" -machine q35,accel="$accel" -m "$mem" -smp "$smp")
[ "$accel" = kvm ] && cmd+=(-cpu host) || cmd+=(-cpu max)
cmd+=(
  -drive if=pflash,format=raw,unit=0,readonly=on,file="$code"
  -drive if=pflash,format=raw,unit=1,file="$vars"
  -display none -monitor none -no-reboot
  -serial "file:$AXV_SERIAL_LOG"
  -nic none
)
if [ -n "$iso" ]; then
  cmd+=(-drive if=none,id=boot,media=cdrom,format=raw,readonly=on,file="$img" -device ide-cd,drive=boot,bootindex=0)
else
  cmd+=(-kernel "$img")
fi
[ "$dbgexit" = 1 ] && cmd+=(-device isa-debug-exit,iobase=0xf4,iosize=0x04)
cmd+=("${extra[@]}")

# --- guard (W10): validate argv if guard.py is present. Interface assumed: guard.py -- <argv...>
here=$(dirname -- "$(realpath -- "$0")")
if [ -f "$here/guard.py" ]; then
  python3 -I "$here/guard.py" -- "${cmd[@]}" || die "guard.py rejected the command line"
fi

if [ "$dry" = 1 ]; then printf '%q ' "${cmd[@]}"; echo; exit 0; fi
printf '%q ' "${cmd[@]}" > "$AXV_RUN_DIR/qemu.cmdline"; echo >> "$AXV_RUN_DIR/qemu.cmdline"
exec "${cmd[@]}"
