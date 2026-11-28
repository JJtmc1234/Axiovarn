#!/bin/sh
# SPDX-License-Identifier: MIT
# Framebuffer check for the exception dump (T034 follow-up, L04-W02). Usage: tests/qemu/panicdup-fb.sh <iso built like panicdup.sh>
# Runs QEMU directly (run-qemu.sh refuses -monitor): same OVMF + ISO + KVM, -display none, a private monitor socket, serial to a file.
# After "AXIOVARN PANIC" shows on serial it takes a screendump and counts the pixels that differ from the most common colour.
# MARK=<text> waits for that text instead (use it on a build without the trigger as the baseline). A blank framebuffer gives ~0; a text dump gives thousands. Scratch: mktemp under $AX_TMP or ~/.cache/axiovarn, removed on exit.
set -eu
ISO=${1:?usage: $0 <iso>}
ROOT=${AX_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$ROOT"
T=$(mktemp -d "$ROOT/panicdupfb.XXXXXX")
pid=""
trap '[ -n "$pid" ] && kill "$pid" 2>/dev/null; rm -rf "$T"' EXIT; trap 'exit 130' INT; trap 'exit 143' TERM
CODE=${OVMF_CODE:-/usr/share/edk2/x64/OVMF_CODE.4m.fd}; VARS=${OVMF_VARS:-/usr/share/edk2/x64/OVMF_VARS.4m.fd}
cp "$VARS" "$T/vars.fd"
ACCEL="accel=kvm,kernel_irqchip=split"; CPU=host
[ -w /dev/kvm ] || { ACCEL="accel=tcg"; CPU=max; }
qemu-system-x86_64 -machine "q35,$ACCEL" -m 256M -smp 1 -no-reboot -cpu "$CPU" \
  -drive "if=pflash,format=raw,unit=0,readonly=on,file=$CODE" -drive "if=pflash,format=raw,unit=1,file=$T/vars.fd" \
  -drive "if=none,id=iso,format=raw,media=cdrom,readonly=on,file=$ISO" -device ide-cd,drive=iso,bootindex=0 \
  -serial "file:$T/serial.log" -display none -monitor "unix:$T/mon.sock,server,nowait" \
  -device isa-debug-exit,iobase=0xf4,iosize=0x04 >/dev/null 2>&1 &
pid=$!
i=0; while [ $i -lt 60 ]; do grep -aq "${MARK:-AXIOVARN PANIC}" "$T/serial.log" 2>/dev/null && break; i=$((i+1)); sleep 1; done
grep -aq "${MARK:-AXIOVARN PANIC}" "$T/serial.log" || { echo "marker not seen within 60 s"; exit 1; }
sleep 1
printf 'screendump %s\n' "$T/fb.ppm" | socat - "UNIX-CONNECT:$T/mon.sock" >/dev/null
sleep 1
python3 -I - "$T/fb.ppm" <<'PY'
import sys, collections
d = open(sys.argv[1], 'rb').read()
parts = d.split(b'\n', 3)
w, h = map(int, parts[1].split()); px = parts[3]
c = collections.Counter(px[i:i+3] for i in range(0, w*h*3, 3))
bg, n = c.most_common(1)[0]
print("screendump %dx%d: background colour %s, non-background pixels = %d" % (w, h, bg.hex(), w*h - n))
sys.exit(0 if w*h - n > 500 else 1)
PY
