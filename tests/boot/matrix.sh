#!/usr/bin/env bash
# tests/boot/matrix.sh: BIOS vs UEFI x KVM vs TCG boot matrix for one ISO. Owner: L06-W14.
# Boots the same read-only ISO on each path headless, captures real serial output,
# strips terminal escape codes, and checks:
#   - Limine's own line says the expected firmware: "(x86-64, BIOS)" or "(x86-64, UEFI)"
#   - the other firmware's line is absent
#   - the kernel banner "Axiovarn kernel booted" is present
# Kernel firmware line (`Axiovarn firmware: ...`) is checked too when present; it is
# reported as "n/a" if the kernel does not print one yet.
# Never touches a physical disk: the only drive is the ISO, read-only. Logs go in $OUTDIR.
# Exit: 0 all runs pass, 1 any run failed, 2 usage/missing input.
set -u
ISO=${ISO:-build/axiovarn.iso}
OUTDIR=${OUTDIR:-build/matrix}
TIMEOUT=${TIMEOUT:-25}          # seconds per run; the kernel halts after the banner, so we kill it
MEM=${MEM:-256M}
QEMU=${QEMU:-qemu-system-x86_64}
OVMF_CODE=${OVMF_CODE:-/usr/share/edk2/x64/OVMF_CODE.4m.fd}
OVMF_VARS=${OVMF_VARS:-/usr/share/edk2/x64/OVMF_VARS.4m.fd}
BANNER=${BANNER:-Axiovarn kernel booted}
RUNS=${RUNS:-1}                 # repeats per cell

case "$ISO$OUTDIR" in /dev/*|*nvme*) echo "matrix: refusing device path" >&2; exit 2;; esac
[ -f "$ISO" ] || { echo "matrix: ISO not found: $ISO" >&2; exit 2; }
[ -f "$OVMF_CODE" ] && [ -f "$OVMF_VARS" ] || { echo "matrix: OVMF not found" >&2; exit 2; }
command -v "$QEMU" >/dev/null || { echo "matrix: no $QEMU" >&2; exit 2; }
mkdir -p "$OUTDIR"; TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT

strip() { sed -E 's/\x1b\[[0-9;?]*[A-Za-z]//g; s/\x1b[()][A-Za-z0-9]//g; s/\r//g' "$1" | tr -d '\000'; }

fail=0
printf '%-5s %-4s %-3s %-9s %-9s %-9s %-8s %s\n' FW ACCEL RUN LIMINE-FW OTHER-FW BANNER KERNEL-FW RESULT
for fw in BIOS UEFI; do
 for accel in KVM TCG; do
  if [ "$accel" = KVM ]; then
    [ -w /dev/kvm ] || { printf '%-5s %-4s %-3s SKIP (no usable /dev/kvm)\n' $fw $accel -; continue; }
    acc=(-enable-kvm -cpu host)
  else acc=(-accel tcg -cpu max); fi
  for i in $(seq "$RUNS"); do
    raw="$OUTDIR/$fw-$accel-$i.raw.log"; clean="$OUTDIR/$fw-$accel-$i.log"
    : > "$raw"
    fwargs=()
    if [ $fw = UEFI ]; then
      cp "$OVMF_VARS" "$TMP/vars.fd"
      # shellcheck disable=SC2054  # commas are part of the QEMU -drive option string
      fwargs=(-drive if=pflash,format=raw,readonly=on,file="$OVMF_CODE" -drive if=pflash,format=raw,file="$TMP/vars.fd")
    fi
    timeout -k 3 "$TIMEOUT" "$QEMU" -machine q35 -m "$MEM" "${acc[@]}" "${fwargs[@]}" \
      -drive if=none,id=cd,format=raw,media=cdrom,readonly=on,file="$ISO" \
      -device ide-cd,drive=cd,bootindex=0 \
      -display none -serial file:"$raw" -monitor none -no-reboot >/dev/null 2>"$OUTDIR/$fw-$accel-$i.qemu.err"
    qrc=$?
    strip "$raw" > "$clean"
    want="x86-64, $fw)"; other=BIOS; [ $fw = BIOS ] && other=UEFI
    rg -qF "$want" "$clean" && lim=ok || lim=MISSING
    rg -qF "x86-64, $other)" "$clean" && oth=PRESENT || oth=absent
    rg -qF "$BANNER" "$clean" && ban=ok || ban=MISSING
    kfw=$(rg -o 'Axiovarn firmware: (\S+)' -r '$1' "$clean" | head -1)
    kres="n/a"
    if [ -n "$kfw" ]; then
      exp=BIOS; [ $fw = UEFI ] && exp=UEFI64
      [ "$kfw" = "$exp" ] && kres="ok($kfw)" || kres="BAD($kfw)"
    fi
    res=PASS
    { [ "$lim" = ok ] && [ "$oth" = absent ] && [ "$ban" = ok ] && [[ $kres != BAD* ]]; } || res=FAIL
    [ "$res" = FAIL ] && fail=1
    printf '%-5s %-4s %-3s %-9s %-9s %-9s %-8s %s (qemu rc=%s)\n' "$fw" "$accel" "$i" "$lim" "$oth" "$ban" "$kres" "$res" "$qrc"
  done
 done
done
echo "logs: $OUTDIR/*.log (cleaned) and *.raw.log (raw)"
exit $fail
