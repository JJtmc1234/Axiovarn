#!/usr/bin/env bash
# scripts/run-qemu.sh: boot build/axiovarn.iso in QEMU with OVMF (UEFI). Owner: L06-W04.
# Never touches a physical disk. The only drive is the ISO, read-only.
set -u

usage() {
cat <<'USAGE'
Usage: scripts/run-qemu.sh [options] [-- extra-qemu-args...]

  --iso PATH          ISO to boot (default: $ISO or build/axiovarn.iso)
  --serial stdio      serial on this terminal (default)
  --serial-file PATH  serial written to PATH (file is truncated)
  --display none      no window (alias: --headless). Default is the QEMU window.
  --debug             add -s -S: gdb stub on tcp::1234, CPU halted until gdb connects
  --no-kvm            force TCG even if /dev/kvm is usable
  --no-debug-exit     omit the isa-debug-exit device
  -h, --help          this text

Environment overrides (defaults in brackets):
  ISO [build/axiovarn.iso]   QEMU [qemu-system-x86_64]
  OVMF_CODE [/usr/share/edk2/x64/OVMF_CODE.4m.fd]
  OVMF_VARS [/usr/share/edk2/x64/OVMF_VARS.4m.fd]  (template only; a temp copy is used)
  MEM [256M]   SMP [1]   GDB_PORT [1234]   QEMU_EXTRA (extra args, same checks as --)

Exit status: QEMU's own. The guest writes value N to I/O port 0xf4 (isa-debug-exit)
and QEMU exits with (N << 1) | 1:
  33  guest pass  (N = 0x10, AX_EXIT_PASS)
  35  guest fail  (N = 0x11, AX_EXIT_FAIL)
  1   guest wrote 0. NOT a pass.
Confirmed on a real boot for 0x10 -> 33 and 0x00 -> 1. 35 follows the same formula
and is not yet run. Plain exit 0 means QEMU quit normally (eg. killed by timeout
gives 124/143 from the caller).
The port 0xf4 write only works under QEMU with the isa-debug-exit device; the
kernel cannot tell QEMU from hardware, so only test builds should use it.
Script errors exit 64 (usage) or 66 (missing input file).
USAGE
}

die() { echo "run-qemu: $*" >&2; exit "${2:-64}"; }

ISO=${ISO:-build/axiovarn.iso}
QEMU=${QEMU:-qemu-system-x86_64}
OVMF_CODE=${OVMF_CODE:-/usr/share/edk2/x64/OVMF_CODE.4m.fd}
OVMF_VARS=${OVMF_VARS:-/usr/share/edk2/x64/OVMF_VARS.4m.fd}
MEM=${MEM:-256M}
SMP=${SMP:-1}
GDB_PORT=${GDB_PORT:-1234}
serial=stdio serial_file= display= debug=0 kvm=auto debug_exit=1
extra=()

# Never let a block device path through, from any source.
check_arg() {
  case "$1" in
    *=/dev/*|/dev/*|*file=/dev/*|*nvme*|*/dev/sd*|*/dev/vd*|*/dev/disk*)
      die "refusing argument that references a device: $1";;
  esac
}

while [ $# -gt 0 ]; do
  case "$1" in
    --iso) [ $# -ge 2 ] || die "--iso needs a value"; ISO=$2; shift 2;;
    --serial) [ $# -ge 2 ] || die "--serial needs a value"
      [ "$2" = stdio ] || die "--serial takes only 'stdio'; use --serial-file PATH for a file"
      serial=stdio; serial_file=; shift 2;;
    --serial-file) [ $# -ge 2 ] || die "--serial-file needs a value"; serial=file; serial_file=$2; shift 2;;
    --display) [ $# -ge 2 ] || die "--display needs a value"
      [ "$2" = none ] || die "--display takes only 'none'"; display=none; shift 2;;
    --headless) display=none; shift;;
    --debug) debug=1; shift;;
    --no-kvm) kvm=off; shift;;
    --no-debug-exit) debug_exit=0; shift;;
    -h|--help) usage; exit 0;;
    --) shift; extra+=("$@"); break;;
    *) usage >&2; die "unknown option: $1";;
  esac
done
# shellcheck disable=SC2206
[ -n "${QEMU_EXTRA:-}" ] && extra+=($QEMU_EXTRA)
for a in "${extra[@]+"${extra[@]}"}"; do check_arg "$a"; done
check_arg "$ISO"; check_arg "$OVMF_CODE"; check_arg "$OVMF_VARS"
[ -n "$serial_file" ] && check_arg "$serial_file"

command -v "$QEMU" >/dev/null 2>&1 || die "QEMU not found: $QEMU" 66
[ -f "$ISO" ]       || die "ISO not found: $ISO (build it with scripts/mkiso.sh)" 66
[ -f "$OVMF_CODE" ] || die "OVMF_CODE not found: $OVMF_CODE" 66
[ -f "$OVMF_VARS" ] || die "OVMF_VARS not found: $OVMF_VARS" 66

if [ "$kvm" = auto ]; then
  # Usable means we can actually open it read-write, not just that it exists.
  if [ -c /dev/kvm ] && [ -r /dev/kvm ] && [ -w /dev/kvm ] && { : </dev/kvm; } 2>/dev/null; then
    kvm=on
  else
    kvm=off
  fi
fi

vars=$(mktemp "${TMPDIR:-/tmp}/axiovarn-ovmf-vars.XXXXXX") || die "mktemp failed" 70
cleanup() { rm -f -- "$vars"; }
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
cp -- "$OVMF_VARS" "$vars" || die "cannot copy OVMF_VARS" 70

args=(-machine q35 -m "$MEM" -smp "$SMP" -no-reboot
  -drive "if=pflash,format=raw,unit=0,readonly=on,file=$OVMF_CODE"
  -drive "if=pflash,format=raw,unit=1,file=$vars"
  -drive "if=none,id=iso,format=raw,media=cdrom,readonly=on,file=$ISO"
  -device ide-cd,drive=iso,bootindex=0)
if [ "$kvm" = on ]; then args+=(-accel kvm -cpu host); else args+=(-accel tcg -cpu max); fi
case $serial in
  stdio) args+=(-serial stdio);;
  file)  args+=(-serial "file:$serial_file");;
esac
[ -n "$display" ] && args+=(-display none)
[ "$debug_exit" = 1 ] && args+=(-device isa-debug-exit,iobase=0xf4,iosize=0x04)
[ "$debug" = 1 ] && args+=(-gdb "tcp::$GDB_PORT" -S)
args+=("${extra[@]+"${extra[@]}"}")

echo "run-qemu: accel=$([ "$kvm" = on ] && echo kvm || echo tcg) iso=$ISO" >&2
# Not exec, so the trap removes the temp VARS copy.
"$QEMU" "${args[@]}"
exit $?
