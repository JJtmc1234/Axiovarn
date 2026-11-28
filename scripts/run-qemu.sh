#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# scripts/run-qemu.sh: boot build/axiovarn.iso in QEMU with OVMF (UEFI). Owner: L06-W04.
# Never touches a physical disk. The only drives are OVMF_CODE (readonly pflash), a temp
# copy of OVMF_VARS and the ISO (readonly cdrom). Extra QEMU args are default-deny.
# KVM runs use kernel_irqchip=split by default (--irqchip default undoes it). That is a
# WORKAROUND for an intermittent UEFI stall, not a fix. See --help.
set -u

usage() {
cat <<'USAGE'
Usage: scripts/run-qemu.sh [options] [-- extra-qemu-args...]

  --iso PATH          ISO to boot (default: $ISO or build/axiovarn.iso)
  --serial stdio      serial on this terminal (default)
  --serial-file PATH  serial written to PATH (truncated). PATH must resolve under
                      $BUILD (default build/) or ~/.cache/axiovarn/, never /dev, never /tmp.
  --headless          accepted no-op. QEMU ALWAYS runs with -display none: this script
  --display none      never opens a window (project rule). Same no-op alias.
  --debug             add -S and a gdb stub on 127.0.0.1:1234 only, CPU halted until gdb connects
  --no-kvm            force TCG even if /dev/kvm is usable
  --no-debug-exit     omit the isa-debug-exit device
  --irqchip split|default  KVM only (ignored for TCG). Default split (env AXV_IRQCHIP).
                      WORKAROUND, NOT A FIX: with KVM's default in-kernel irqchip, UEFI boots
                      intermittently stall in OVMF/Limine (guest RIP ~0xef5782d). Measured by
                      L08-W01: 0/70 stalls with kernel_irqchip=split vs 9/70 with default. Cause
                      unproven. split emulates the IOAPIC in userspace QEMU. 'default' removes
                      the workaround. Only this option sets it, never QEMU_EXTRA.
  -h, --help          this text

Environment overrides (defaults in brackets):
  ISO [<repo>/build/axiovarn.iso]   QEMU [qemu-system-x86_64]   BUILD [<repo>/build]
  BUILD must resolve under <repo>/build or inside ~/.cache/axiovarn (eg. ~/.cache/axiovarn/<id>/build).
  AX_CACHE must resolve inside ~/.cache/axiovarn. Symlink escapes and commas are refused.
  AX_CACHE [~/.cache/axiovarn/run-qemu]  holds the temp OVMF VARS copy (stale ones over
    1 day are deleted at start). Writable roots: $BUILD, ~/.cache/axiovarn, $AX_CACHE.
  OVMF_CODE [/usr/share/edk2/x64/OVMF_CODE.4m.fd]
  OVMF_VARS [/usr/share/edk2/x64/OVMF_VARS.4m.fd]  (template only; a temp copy is used)
  AXV_IRQCHIP [split]   MEM [256M]   SMP [1]   GDB_PORT [1234]   QEMU_EXTRA (extra args, same whitelist as --)

Extra QEMU args (after -- or in QEMU_EXTRA) are default-deny. Allowed only:
  -no-reboot -no-shutdown -s -S
  -m N[M|G]   -smp N   -cpu NAME   -d LOGITEMS   -monitor none
  -D FILE (resolves under the writable roots above)
  -device TYPE[,opts] with TYPE in isa-debug-exit virtio-rng-pci qemu-xhci usb-kbd
      usb-mouse e1000 virtio-net-pci (opts: letters digits _ . , = : - only, no / or quotes)
  -netdev user,id=NAME,restrict=on   (exactly this form: restrict=on blocks all host network
      access, only the built-in gateway answers; no hostfwd, guestfwd, smb, tftp, bridge or tap)
  -nic none   (stops QEMU adding its implicit NIC)
Everything else (-drive -hda -blockdev -cdrom -fd* -kernel -initrd -chardev -pidfile
-object -display -vga -vnc -spice -nographic, positional images, long --forms)
is refused. -serial stdio works with -display none (QEMU keeps the terminal as serial).

Exit status: QEMU's own. The guest writes value N to I/O port 0xf4 (isa-debug-exit,
iobase=0xf4 iosize=4, so outl) and QEMU exits with (N << 1) | 1:
  33  guest pass  (N = 0x10, AX_EXIT_PASS)
  35  guest fail  (N = 0x11, AX_EXIT_FAIL)
  1   guest wrote 0. NOT a pass.
Confirmed on real boots: 0x10 -> 33, 0x11 -> 35, 0x00 -> 1. Plain exit 0 means QEMU
quit normally. A caller's timeout gives 124. SIGTERM or SIGINT sent to this script
stops QEMU and exits 143 or 130. The port 0xf4 write only works under QEMU with the
isa-debug-exit device; the kernel cannot tell QEMU from hardware, so only test builds
should use it.
Script errors exit 64 (usage or refused argument) or 66 (missing input file) or 70.
USAGE
}

die() { echo "run-qemu: $1" >&2; exit "${2:-64}"; }

REPO=$(realpath -m -- "$(dirname -- "${BASH_SOURCE[0]}")/..")
ISO=${ISO:-$REPO/build/axiovarn.iso}
QEMU=${QEMU:-qemu-system-x86_64}
BUILD=${BUILD:-$REPO/build}
[ -n "${HOME:-}" ] || { echo "run-qemu: HOME is not set" >&2; exit 64; }
AX_CACHE=${AX_CACHE:-$HOME/.cache/axiovarn/run-qemu}
OVMF_CODE=${OVMF_CODE:-/usr/share/edk2/x64/OVMF_CODE.4m.fd}
OVMF_VARS=${OVMF_VARS:-/usr/share/edk2/x64/OVMF_VARS.4m.fd}
MEM=${MEM:-256M}
SMP=${SMP:-1}
GDB_PORT=${GDB_PORT:-1234}
serial=stdio serial_file= debug=0 irqchip=${AXV_IRQCHIP:-split} kvm=auto debug_exit=1
extra=()

# Resolve symlinks and . .. // . Works for paths that do not exist yet.
rp() { realpath -m -- "$1" 2>/dev/null; }

# Reads (ISO, OVMF): refuse anything that resolves into /dev or is a device node.
reject_device() {
  local r; r=$(rp "$1") || die "cannot resolve path: $1"
  no_comma "$1"; no_comma "$r"
  case $r in /dev|/dev/*|/proc/*|/sys/*) die "refusing device path: $1 (resolves to $r)";; esac
  if [ -b "$r" ] || [ -c "$r" ]; then die "refusing device node: $1"; fi
}

# Writes (--serial-file, -D): must resolve under $BUILD, ~/.cache/axiovarn or $AX_CACHE.
BUILD_R=$(rp "$BUILD"); CACHE_R=$(rp "$AX_CACHE"); CACHE_ROOT_R=$(rp "$HOME/.cache/axiovarn")
case $BUILD_R in
  "$REPO"/build|"$REPO"/build/*) ;;
  "$CACHE_ROOT_R"/?*) ;;
  *) die "BUILD must resolve under $REPO/build or inside $CACHE_ROOT_R: $BUILD";;
esac
case $CACHE_R in "$CACHE_ROOT_R"|"$CACHE_ROOT_R"/*) ;; *) die "AX_CACHE must resolve inside $CACHE_ROOT_R: $AX_CACHE";; esac
case $CACHE_ROOT_R in "$HOME"/.cache/axiovarn) ;; *) die "~/.cache/axiovarn must not be a symlink elsewhere: $CACHE_ROOT_R";; esac
# Commas would inject QEMU option keys into -drive file=... and -serial file:..., so refuse them.
no_comma() { case $1 in *,*) die "refusing comma in path: $1";; esac; }
no_comma "$BUILD_R"
safe_write_path() {
  local r; r=$(rp "$1") || die "cannot resolve path: $1"
  no_comma "$r"
  case $r in
    "$BUILD_R"/*|"$CACHE_ROOT_R"/*) ;;
    *) die "refusing write path outside $BUILD_R and $CACHE_ROOT_R: $1 (resolves to $r)";;
  esac
  case $r in /dev/*|/proc/*|/sys/*) die "refusing device path: $1";; esac
  if [ -b "$r" ] || [ -c "$r" ] || [ -p "$r" ] || [ -S "$r" ]; then die "refusing special file: $1"; fi
  [ -d "$r" ] && die "refusing directory: $1"
  return 0
}

# Default-deny filter for extra QEMU args. Fills $extra_ok.
extra_ok=()
filter_extra() {
  local a v t
  while [ $# -gt 0 ]; do
    a=$1; shift
    case $a in
      -no-reboot|-no-shutdown|-s|-S) extra_ok+=("$a");;
      -m|-smp|-cpu|-d|-D|-monitor|-device|-netdev|-nic)
        [ $# -ge 1 ] || die "$a needs a value"
        v=$1; shift
        case $a in
          -m)   [[ $v =~ ^[0-9]+[MG]?$ ]] || die "refused -m value: $v";;
          -smp) [[ $v =~ ^[0-9]+$ ]] || die "refused -smp value: $v";;
          -cpu) [[ $v =~ ^[A-Za-z0-9_.,=+-]+$ ]] || die "refused -cpu value: $v";;
          -d)   [[ $v =~ ^[a-z0-9_,]+$ ]] || die "refused -d value: $v";;
          -D)   safe_write_path "$v";;
          -monitor) [ "$v" = none ] || die "refused -monitor value: $v (only none)";;
          -netdev) [[ $v =~ ^user,id=[A-Za-z0-9_]+,restrict=on$ ]] \
                     || die "refused -netdev value: $v (only user,id=NAME,restrict=on: no host network, no forwards)";;
          -nic)    [ "$v" = none ] || die "refused -nic value: $v (only none)";;
          -device)
            [[ $v =~ ^[A-Za-z0-9_.,=:-]+$ ]] || die "refused -device value: $v"
            t=${v%%,*}
            case $t in
              isa-debug-exit|virtio-rng-pci|qemu-xhci|usb-kbd|usb-mouse|e1000|virtio-net-pci) ;;
              *) die "refused -device type: $t";;
            esac;;
        esac
        extra_ok+=("$a" "$v");;
      *) die "refused extra QEMU argument: $a";;
    esac
  done
}

while [ $# -gt 0 ]; do
  case "$1" in
    --iso) [ $# -ge 2 ] || die "--iso needs a value"; ISO=$2; shift 2;;
    --serial) [ $# -ge 2 ] || die "--serial needs a value"
      [ "$2" = stdio ] || die "--serial takes only 'stdio'; use --serial-file PATH for a file"
      serial=stdio; serial_file=; shift 2;;
    --serial-file) [ $# -ge 2 ] || die "--serial-file needs a value"; serial=file; serial_file=$2; shift 2;;
    --display) [ $# -ge 2 ] || die "--display needs a value"
      [ "$2" = none ] || die "--display takes only 'none' (this script never opens a window)"; shift 2;;
    --headless) shift;;
    --debug) debug=1; shift;;
    --no-kvm) kvm=off; shift;;
    --no-debug-exit) debug_exit=0; shift;;
    --irqchip) [ $# -ge 2 ] || die "--irqchip needs a value"; irqchip=$2; shift 2;;
    -h|--help) usage; exit 0;;
    --) shift; extra+=("$@"); break;;
    *) usage >&2; die "unknown option: $1";;
  esac
done
# QEMU_EXTRA is split on whitespace only. Quotes are not interpreted, so quoted
# tokens fail the value checks below.
if [ -n "${QEMU_EXTRA:-}" ]; then
  # shellcheck disable=SC2206
  qe=($QEMU_EXTRA); extra+=("${qe[@]}")
fi
filter_extra "${extra[@]+"${extra[@]}"}"
reject_device "$ISO"; reject_device "$OVMF_CODE"; reject_device "$OVMF_VARS"
[ "$serial" = file ] && safe_write_path "$serial_file"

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

no_comma "$CACHE_R"
mkdir -p -- "$CACHE_R" || die "cannot create $CACHE_R" 70
find "$CACHE_R" -maxdepth 1 -type f -name 'ovmf-vars.*' -mtime +0 -delete 2>/dev/null
vars=$(mktemp "$CACHE_R/ovmf-vars.XXXXXX") || die "mktemp failed" 70
pid=
sig=0
cleanup() { rm -f -- "$vars"; }
trap cleanup EXIT
# Forward TERM/INT to QEMU and remember which one came. The wait loop below then ends.
on_sig() { sig=$1; [ -n "$pid" ] && kill -TERM "$pid" 2>/dev/null; }
trap 'on_sig 143' TERM
trap 'on_sig 130' INT
cp -- "$OVMF_VARS" "$vars" || die "cannot copy OVMF_VARS" 70

case $irqchip in split|default) ;; *) die "bad --irqchip: $irqchip (split|default)";; esac
if [ "$kvm" = on ]; then
  machine=q35,accel=kvm
  if [ "$irqchip" = split ]; then
    machine=$machine,kernel_irqchip=split
    echo "run-qemu: WORKAROUND kernel_irqchip=split (UEFI stall under KVM default irqchip)" >&2
  fi
else
  machine=q35,accel=tcg   # TCG has no in-kernel irqchip: --irqchip is ignored
fi
args=(-machine "$machine" -m "$MEM" -smp "$SMP" -no-reboot
  -drive "if=pflash,format=raw,unit=0,readonly=on,file=$OVMF_CODE"
  -drive "if=pflash,format=raw,unit=1,file=$vars"
  -drive "if=none,id=iso,format=raw,media=cdrom,readonly=on,file=$ISO"
  -device ide-cd,drive=iso,bootindex=0)
if [ "$kvm" = on ]; then args+=(-cpu host); else args+=(-cpu max); fi
case $serial in
  stdio) args+=(-serial stdio);;
  file)  args+=(-serial "file:$(rp "$serial_file")");;
esac
args+=(-display none)   # always: this script never opens a window
[ "$debug_exit" = 1 ] && args+=(-device isa-debug-exit,iobase=0xf4,iosize=0x04)
[ "$debug" = 1 ] && args+=(-gdb "tcp:127.0.0.1:$GDB_PORT" -S)
args+=("${extra_ok[@]+"${extra_ok[@]}"}")

echo "run-qemu: accel=$([ "$kvm" = on ] && echo kvm || echo tcg) iso=$ISO" >&2
# Background + wait so a signal sent to this script alone still reaches QEMU, and the
# EXIT trap removes the temp VARS copy. <&0 keeps the terminal for -serial stdio.
"$QEMU" "${args[@]}" <&0 &
pid=$!
rc=
while [ -z "$rc" ]; do
  wait "$pid"; r=$?
  # wait returns >128 when interrupted by a trapped signal while the child still runs.
  if kill -0 "$pid" 2>/dev/null; then continue; fi
  rc=$r
done
[ "$sig" -ne 0 ] && exit "$sig"
exit "$rc"
