#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# T038 W07: QEMU BIOS (SeaBIOS) boot test of an Axiovarn stage 1 disk image.
# Image FILES only. Never opens a block device. No sudo, no mount, no loop.
#
# Usage: run-bios.sh [IMAGE]       (or AXV_T038_IMAGE=IMAGE)
#   With no IMAGE it builds one with `tools/installer/mkimage.py build` and needs
#   KERNEL_ELF (alias AXV_TEST_KERNEL) = a kernel built with CFLAGS=-DAX_BOOT_TEST=1 (exits 33 at boot).
# Env: AXV_MKIMAGE, KERNEL_ELF, AXV_LIMINE_CONF [boot/limine.conf], AXV_QEMU_TIMEOUT [60],
#      AXV_SCRATCH / AXIOVARN_SCRATCH [~/.cache/axiovarn/scratch] (private mktemp dir, only ours removed).
# Needs tests/installer/qemu/qemu_common.sh (W06, the only copy of run/timeout/result/suite code). Missing => FAIL, never skip.
# KEEP=1 keeps the scratch dir with the serial and QEMU logs.
# Positive run also calls qc_check_suites (kernel AXV-TEST suite failures fail the run).
#
# Cases (one QEMU-RESULT line each; the LAST word of every PASS/FAIL line says which):
#   bios-boot            unmodified image, SeaBIOS: qemu_rc must be exactly 33 and the serial log must
#                        show "firmware: BIOS".
#   bios-bootcode-zeroed MBR bytes 0..445 (Limine stage 1 boot code) zeroed on a copy.
#                        Symptom required: qemu_rc=124 (SeaBIOS finds nothing to run and sits there),
#                        exactly one disk read (sector 0), no kernel banner.
#   bios-stage2-zeroed   the EF02 partition (Limine stage 2 data) zeroed on a copy.
#                        Symptom required: qemu_rc=0 (guest reset, QEMU runs with -no-reboot so it exits 0),
#                        more than one disk read (stage 1 ran and tried to load stage 2), no banner.
#   bios-limine-sys-zeroed  /boot/limine/limine-bios.sys on the ESP overwritten with zeros (same size).
#                        Symptom required: qemu_rc=124 (Limine stage 2 cannot load and waits), more than one disk read, no banner.
# "QEMU actually started" evidence for every negative: QEMU's own -D log exists and records at least
# one virtio-blk read of sector 0, i.e. SeaBIOS booted and read the disk. A QEMU that failed to start,
# or a missing image, cannot satisfy that. The 'rc=0 means guest reset' reading was checked once by hand:
# the same image WITHOUT -no-reboot read sector 0 36 times in 8 s (it reboots in a loop).
# Exit codes: 0 all pass, 1 a case failed, 2 usage / missing tool.
# Evidence label: "QEMU run" only for the QEMU-RESULT lines printed by this script.
set -u

HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
REPO=$(cd "$HERE/../../.." && pwd)
if [ ! -f "$HERE/qemu_common.sh" ]; then echo "FAIL run-bios: tests/installer/qemu/qemu_common.sh missing (W06's shared helper)"; exit 2; fi
# shellcheck source=qemu_common.sh
. "$HERE/qemu_common.sh"
QC_DIE_RC=2
fail() { echo "FAIL run-bios: $*"; exit 2; }

TMO=${AXV_QEMU_TIMEOUT:-60}
IMG=${1:-${AXV_T038_IMAGE:-}}
for t in "$QEMU" cmp dd timeout mcopy mdir sgdisk rg awk stat head cp mktemp sed tail; do qc_need_tool "$t"; done   # every external tool used below; a missing one fails by name
qc_scratch_new                       # private dir under $AXV_SCRATCH|$AXIOVARN_SCRATCH|~/.cache/axiovarn/scratch
SCR=$QC_SCRATCH
if [ "${KEEP:-0}" = 1 ]; then trap - EXIT; echo "KEEP=1: scratch and serial logs kept in $SCR (remove it yourself)"; fi
trap 'exit 130' INT TERM             # EXIT trap from qc_scratch_new still runs

if [ -z "$IMG" ]; then
    MKIMAGE=${AXV_MKIMAGE:-$REPO/tools/installer/mkimage.py}
    KERNEL=${KERNEL_ELF:-${AXV_TEST_KERNEL:-}}   # KERNEL_ELF wins (same name as W06); AXV_TEST_KERNEL is a legacy alias
    CONF=${AXV_LIMINE_CONF:-$REPO/boot/limine.conf}
    [ -n "$KERNEL" ] || fail "no IMAGE and KERNEL_ELF unset (kernel built with CFLAGS=-DAX_BOOT_TEST=1)"
    qc_need_file "$KERNEL" "test kernel"; qc_need_file "$MKIMAGE" mkimage.py; qc_need_file "$CONF" limine.conf
    qc_need_tool python3
    IMG=$SCR/stage1.img
    python3 -I "$MKIMAGE" build --kernel "$KERNEL" --limine-conf "$CONF" --size 256M --esp-mib 64 --root-mib 8 "$IMG" \
        >"$SCR/mkimage.log" 2>&1 || { tail -n 15 "$SCR/mkimage.log"; fail "mkimage build failed"; }
    echo "built image via mkimage build"
fi
[ -L "$IMG" ] && fail "refusing symlink: $IMG"
[ -f "$IMG" ] || fail "not a regular file: $IMG"

if [ -c /dev/kvm ] && [ -r /dev/kvm ] && [ -w /dev/kvm ]; then ACCEL=kvm; else ACCEL=tcg; fi
echo "accel=$ACCEL (qemu_common.sh chooses KVM when /dev/kvm is usable, else TCG)"

fails=0
result() { # NAME MODE RC LOG REASON
    if declare -F qc_result >/dev/null; then qc_result "$@"; else
        echo "QEMU-RESULT name=$1 mode=$2 qemu_rc=$3 log=$4 reason=$5 accel=$ACCEL"; fi
}
reads() { rg -c 'virtio_blk_handle_read .*sector [0-9]+ nsectors' "$1" 2>/dev/null || echo 0; }
sector0() { rg -c 'sector 0 nsectors' "$1" 2>/dev/null || echo 0; }

# boot NAME IMAGE -> sets RC, SER, QL
boot() {
    local n=$1 img=$2
    SER=$SCR/$n.serial; QL=$SCR/$n.qemulog
    qc_run "$img" "$SER" "$TMO" -D "$QL" -d "cpu_reset,trace:virtio_blk_handle_read"; RC=$QC_RC
}
started() { [ -s "$1" ] && [ "$(sector0 "$1")" -ge 1 ]; }   # QEMU log exists and SeaBIOS read sector 0

# --- positive
boot pos "$IMG"
result bios-boot positive "$RC" "$SER" "SeaBIOS boots the unmodified stage 1 image, want 33 and firmware: BIOS"
if qc_expect_exit 33 "$RC" && qc_log_has "$SER" 'firmware: BIOS' && started "$QL" && qc_check_suites "$SER"; then echo "bios-boot PASS"
else echo "bios-boot FAIL"; tail -n 15 "$SER" "$SER.qemu-stderr" 2>/dev/null | sed 's/^/  | /'; fails=$((fails+1)); fi

neg() { # NAME IMAGE REASON WANT_RC(or any) MINREADS
    local n=$1 img=$2 reason=$3 want=$4 minreads=$5 ok=1
    boot "$n" "$img"
    local why="$reason; want rc=$want, reads>=$minreads, no banner; measured disk reads=$(reads "$QL"), sector-0 reads=$(sector0 "$QL") (QEMU trace log: proves SeaBIOS ran and read the disk, does NOT prove why the guest stopped)"
    [ "$want" = 124 ] && why="$why; rc 124 is a TIMEOUT: the guest hung until timeout killed QEMU"
    [ "$want" = 0 ] && why="$why; rc 0: the guest reset and -no-reboot made QEMU exit cleanly"
    result "$n" negative "$RC" "$SER" "$why"
    [ "$RC" -ne 33 ] || { echo "  $n: rc is 33"; ok=0; }
    [ "$want" = any ] || [ "$RC" -eq "$want" ] || { echo "  $n: rc=$RC, wanted $want"; ok=0; }
    started "$QL" || { echo "  $n: QEMU did not demonstrably start (no sector-0 read in $QL)"; ok=0; }
    [ "$(reads "$QL")" -ge "$minreads" ] || { echo "  $n: only $(reads "$QL") disk reads, wanted >=$minreads"; ok=0; }
    qc_log_has "$SER" 'Axiovarn' && { echo "  $n: kernel banner present"; ok=0; }
    [ "$n" = bios-bootcode-zeroed ] && [ "$(reads "$QL")" -ne 1 ] && { echo "  $n: expected exactly 1 read"; ok=0; }
    if [ "$ok" -eq 1 ]; then echo "$n PASS (rc=$RC, reads=$(reads "$QL"), kernel never reached)"; else echo "$n FAIL"; fails=$((fails+1)); fi
}
damaged() { # NAME -> copy of IMG at $SCR/NAME.img
    cp --reflink=auto -- "$IMG" "$SCR/$1.img" || fail "copy failed"
}
differs() { cmp -s -- "$IMG" "$1" && { echo "FAIL run-bios: damage to $1 changed nothing, control invalid"; fails=$((fails+1)); return 1; }; return 0; }

# --- negative 1: MBR boot code
damaged n1; dd if=/dev/zero of="$SCR/n1.img" bs=1 count=446 conv=notrunc status=none || fail "damage n1"
differs "$SCR/n1.img" && neg bios-bootcode-zeroed "$SCR/n1.img" "MBR bytes 0..445 zeroed" 124 1

# --- negative 2: EF02 partition (stage 2 data)
n=$(sgdisk -p "$IMG" 2>/dev/null | awk '$6=="EF02"{print $1; exit}')
[ -n "$n" ] || fail "image has no EF02 partition, control cannot be built"
info=$(sgdisk -i "$n" "$IMG"); fs=$(echo "$info" | awk '/First sector/{print $3}'); le=$(echo "$info" | awk '/Last sector/{print $3}')
damaged n2; dd if=/dev/zero of="$SCR/n2.img" bs=512 seek="$fs" count=$((le-fs+1)) conv=notrunc status=none || fail "damage n2"
differs "$SCR/n2.img" && neg bios-stage2-zeroed "$SCR/n2.img" "EF02 sectors $fs..$le zeroed" 0 2

# --- negative 3: limine-bios.sys on the ESP
e=$(sgdisk -p "$IMG" 2>/dev/null | awk '$6=="EF00"{print $1; exit}')
[ -n "$e" ] || fail "image has no ESP"
eo=$(( $(sgdisk -i "$e" "$IMG" | awk '/First sector/{print $3}') * 512 ))
mdir -i "$IMG@@$eo" ::/boot/limine 2>/dev/null | rg -qi 'limine-b' || fail "limine-bios.sys not found at ::/boot/limine on the ESP of $IMG"
mcopy -n -i "$IMG@@$eo" ::/boot/limine/limine-bios.sys "$SCR/lbs.orig" 2>/dev/null || fail "cannot read limine-bios.sys from the ESP"
head -c "$(stat -c %s "$SCR/lbs.orig")" /dev/zero > "$SCR/lbs.zero"
damaged n3; mcopy -D o -i "$SCR/n3.img@@$eo" "$SCR/lbs.zero" ::/boot/limine/limine-bios.sys || fail "damage n3"
differs "$SCR/n3.img" && neg bios-limine-sys-zeroed "$SCR/n3.img" "ESP /boot/limine/limine-bios.sys zeroed" 124 2

[ "$fails" -eq 0 ] && { echo "ALL PASS (accel=$ACCEL)"; exit 0; } || { echo "FAILED ($fails case(s), accel=$ACCEL)"; exit 1; }
