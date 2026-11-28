#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# T038 (L09-W06): boot an installed-shape disk image under QEMU + OVMF (UEFI) on virtio-blk.
#   Positive: the boot-test kernel runs and the guest exits through isa-debug-exit: REAL qemu exit code 33.
#   Negative control: BOOTX64.EFI zeroed on the ESP: exit must NOT be 33 and OVMF must log a boot failure.
# Evidence level: QEMU run (serial logs kept in the scratch dir). Image from tools/installer/mkimage.py build (real pipeline);
# AX_STUB_IMAGE=1 selects the old hand-made stub. A missing tool/firmware/kernel is a FAIL, never a skip.
# Strict by default: any `AXV-TEST END <suite> fail=N>0` or AXV-TEST FAIL line in any suite is a FAIL. AX_STRICT_SUITES=0 opts out with a loud WARN.
# Env: KERNEL_ELF (prebuilt AX_BOOT_TEST kernel; else built in scratch), OVMF_CODE, OVMF_VARS, KEEP=1 keeps scratch.
set -u
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
# shellcheck source=qemu_common.sh
. "$here/qemu_common.sh"
QC_DIE_RC=70
OVMF_CODE=${OVMF_CODE:-/usr/share/edk2/x64/OVMF_CODE.4m.fd}
OVMF_VARS=${OVMF_VARS:-/usr/share/edk2/x64/OVMF_VARS.4m.fd}
fail=0
bad() { echo "FAIL $*"; fail=1; }

# Paths go into -drive file=... where a comma would inject QEMU options: refuse them.
for v in OVMF_CODE OVMF_VARS KERNEL_ELF; do
  case ${!v:-} in *,*) echo "FAIL comma in $v path (would inject qemu drive options)"; exit 70;; esac
done
for t in "$QEMU" sgdisk mformat mcopy mmd truncate timeout; do command -v "$t" >/dev/null 2>&1 || { echo "FAIL missing tool $t"; exit 70; }; done
qemu_ver=$("$QEMU" --version 2>&1 | head -1)
case $qemu_ver in *"QEMU emulator"*) ;; *) echo "FAIL $QEMU is not QEMU: $qemu_ver"; exit 70;; esac
for f in "$OVMF_CODE" "$OVMF_VARS" /usr/share/limine/BOOTX64.EFI "$root/boot/limine.conf"; do
  [ -f "$f" ] || { echo "FAIL missing file $f"; exit 70; }
done
qc_scratch_new
case $QC_SCRATCH in *,*) echo "FAIL comma in scratch path: $QC_SCRATCH"; exit 70;; esac
# keep_fail: on a failure that points the reader at a log inside scratch, drop the EXIT trap so the dir survives.
keep_fail() { trap - EXIT; echo "# scratch kept for inspection: $QC_SCRATCH" >&2; exit 70; }
[ -n "${KEEP:-}" ] && trap - EXIT && echo "# scratch kept: $QC_SCRATCH" >&2

kernel=${KERNEL_ELF:-}
if [ -z "$kernel" ]; then
  kernel=$QC_SCRATCH/build/kernel.elf
  ( cd "$root" && BUILD="$QC_SCRATCH/build" CFLAGS=-DAX_BOOT_TEST=1 bash scripts/build-kernel.sh >"$QC_SCRATCH/build.log" 2>&1 ) \
    || { echo "FAIL kernel build failed, see $QC_SCRATCH/build.log"; tail -5 "$QC_SCRATCH/build.log"; keep_fail; }
fi
[ -f "$kernel" ] || { echo "FAIL kernel not found: $kernel"; exit 70; }

# run NAME MODE IMG TIMEOUT: one QEMU run, firmware = OVMF with a private writable VARS copy
run_one() {
  local name=$1 mode=$2 img=$3 to=$4 log="$QC_SCRATCH/$1.serial.log"
  cp -- "$OVMF_VARS" "$QC_SCRATCH/$name.vars.fd"
  qc_run "$img" "$log" "$to" \
    -drive "if=pflash,format=raw,unit=0,readonly=on,file=$OVMF_CODE" \
    -drive "if=pflash,format=raw,unit=1,file=$QC_SCRATCH/$name.vars.fd"
  RUN_RC=$QC_RC; RUN_LOG=$log
}

# --- image: real pipeline (mkimage build = GPT + espdeploy ESP + Limine BIOS + rootfs placeholder).
# AXIOVARN_TOOLS_DIR must hold mkimage.py, espdeploy.py, imgguard.py, rootfs_placeholder.py, detect.py
# (default: this repo's tools/installer; the modules live on separate T038 branches until integration).
# AX_STUB_IMAGE=1 uses make-stub-image.sh instead and is labelled STUB in the output.
TOOLS=${AXIOVARN_TOOLS_DIR:-$root/tools/installer}
img_kind=mkimage
if [ -n "${AX_STUB_IMAGE:-}" ]; then
  img_kind=STUB
  CONF_SRC="$root/boot/limine.conf" "$here/make-stub-image.sh" "$QC_SCRATCH/ok.img" "$kernel" || { echo "FAIL image build (stub)"; exit 70; }
else
  for m in mkimage.py espdeploy.py imgguard.py rootfs_placeholder.py detect.py; do
    [ -f "$TOOLS/$m" ] || { echo "FAIL missing $TOOLS/$m (set AXIOVARN_TOOLS_DIR, or AX_STUB_IMAGE=1 for the stub)"; exit 70; }
  done
  sed 's/^timeout:.*/timeout: 0/' "$root/boot/limine.conf" > "$QC_SCRATCH/limine.conf"
  AXIOVARN_SCRATCH="$QC_BASE" PYTHONDONTWRITEBYTECODE=1 python3 -I "$TOOLS/mkimage.py" build "$QC_SCRATCH/ok.img" \
    --kernel "$kernel" --limine-conf "$QC_SCRATCH/limine.conf" --esp-mib 40 --root-mib 8 >"$QC_SCRATCH/mkimage.log" 2>&1 \
    || { echo "FAIL mkimage build failed"; tail -5 "$QC_SCRATCH/mkimage.log"; keep_fail; }
fi
echo "# image built by $img_kind: $QC_SCRATCH/ok.img" >&2

# --- positive
run_one uefi-positive positive "$QC_SCRATCH/ok.img" 90
reason=guest_exit_33
if [ "$RUN_RC" != 33 ]; then bad "positive: expected qemu exit 33, got $RUN_RC"; reason=unexpected_exit_$RUN_RC
elif ! qc_log_has "$RUN_LOG" 'BdsDxe: starting Boot'; then bad "positive: exit 33 but OVMF never started the disk entry"; reason=no_firmware_boot_in_log
elif ! qc_log_has "$RUN_LOG" 'AXV-TEST END boot pass=[0-9]+ fail=0'; then bad "positive: exit 33 but no passing boot suite END line"; reason=no_boot_suite_pass
fi
if [ "$reason" = guest_exit_33 ] && ! qc_check_suites "$RUN_LOG"; then bad "positive: a kernel suite failed (strict by default; AX_STRICT_SUITES=0 opts out)"; reason=kernel_suite_failed; fi
qc_result uefi-positive positive "$RUN_RC" "$RUN_LOG" "$reason" image=$img_kind
pos_ok=$([ "$fail" = 0 ] && echo 1 || echo 0)

# NEGATIVE ASSERTION (deliberate, differs from qc_expect_not_exit): the pass condition is the SYMPTOM, not the rc.
# With the loader zeroed OVMF finds no bootable option and waits at its boot menu, so QEMU never exits by itself and the
# real rc is 124 (our timeout). A bare 124 would also be what a broken harness gives, so 124 is accepted ONLY together
# with `BdsDxe: failed to load Boot` in the serial log AND no AXV-TEST output. rc 33 is always a FAIL.
# --- negative control: byte-for-byte copy of the SAME image that just passed, with BOOTX64.EFI zeroed in place.
# Only that file differs, so a boot failure here is caused by the corruption, not by the image or the firmware setup.
cp -- "$QC_SCRATCH/ok.img" "$QC_SCRATCH/bad.img"
esp_off=
for i in 1 2 3 4 5 6; do
  if sgdisk -i "$i" "$QC_SCRATCH/bad.img" 2>/dev/null | grep -q "Partition name: 'ESP'"; then
    esp_off=$(( $(sgdisk -i "$i" "$QC_SCRATCH/bad.img" | awk '/First sector:/{print $3}') * 512 )); break
  fi
done
[ -n "$esp_off" ] || { echo "FAIL cannot find ESP in image"; exit 70; }
export MTOOLS_SKIP_CHECK=1
efi_size=$(mdir -i "$QC_SCRATCH/bad.img@@$esp_off" ::/EFI/BOOT 2>/dev/null | awk '/BOOTX64/{print $3}')
[ -n "$efi_size" ] && [ "$efi_size" -gt 0 ] || { echo "FAIL BOOTX64.EFI not found on ESP"; exit 70; }
head -c "$efi_size" /dev/zero > "$QC_SCRATCH/zero.efi"
mcopy -o -i "$QC_SCRATCH/bad.img@@$esp_off" "$QC_SCRATCH/zero.efi" ::/EFI/BOOT/BOOTX64.EFI || { echo "FAIL corrupting ESP"; exit 70; }
mcopy -i "$QC_SCRATCH/bad.img@@$esp_off" ::/EFI/BOOT/BOOTX64.EFI "$QC_SCRATCH/readback.efi" || { echo "FAIL reading back ESP"; exit 70; }
[ "$(tr -d '\0' < "$QC_SCRATCH/readback.efi" | wc -c)" = 0 ] || { echo "FAIL corruption did not take"; exit 70; }
run_one uefi-negative negative "$QC_SCRATCH/bad.img" 25
reason=boot_failed
if [ "$RUN_RC" = 33 ]; then bad "negative: corrupted ESP still exited 33"; reason=false_pass_exit_33
elif ! qc_log_has "$RUN_LOG" 'BdsDxe: failed to load Boot'; then bad "negative: exit $RUN_RC but no boot failure line in log"; reason=no_failure_in_log
elif qc_log_has "$RUN_LOG" 'AXV-TEST'; then bad "negative: kernel ran although BOOTX64.EFI was zeroed"; reason=kernel_ran
else
  if qc_log_has "$RUN_LOG" 'BdsDxe: No bootable option'; then reason=no_bootable_option_found
  else reason=boot_entry_failed_to_load; fi
  [ "$RUN_RC" = 124 ] && reason=${reason}_firmware_waits_at_boot_menu_until_timeout
fi
qc_result uefi-negative negative "$RUN_RC" "$RUN_LOG" "$reason" image=$img_kind

[ "$fail" = 0 ] && echo "PASS run-uefi (positive qemu_rc=33, negative control rejected)" || echo "FAIL run-uefi"
exit "$fail"
