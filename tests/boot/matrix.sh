#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# tests/boot/matrix.sh: BIOS vs UEFI x KVM vs TCG boot matrix for one ISO. Owner: L06-W14.
# Boots the same read-only ISO on each path headless, captures real serial output,
# strips terminal escape codes, and checks:
#   - the kernel's own `Axiovarn firmware:` line (authoritative, see below)
#   - Limine's header "(x86-64, BIOS|UEFI)": informational by default (it is not printed when
#     the ISO was built with BOOT_TIMEOUT=0); LIMINE_LINE=required enforces it
#   - the other firmware's Limine header must never appear (contradiction = FAIL)
#   - qemu rc must be 124 (the expected timeout kill of the halted kernel); any other status is a FAIL even
#     when the banner was printed (a crash/triple fault after the banner under -no-reboot exits 0)
#   - the kernel banner "Axiovarn kernel booted" is present
# The kernel line `Axiovarn firmware: BIOS|UEFI64` is REQUIRED and must match the firmware
# under test (missing or mismatching = FAIL).
# Never touches a physical disk: the only drive is the ISO, read-only. Logs go in $OUTDIR.
# Exit: 0 all runs pass, 1 any run failed, 2 usage/missing input.
set -u
ISO=${ISO:-build/axiovarn.iso}
AX_CACHE=${AX_CACHE:-$HOME/.cache/axiovarn}
if [ -z "${OUTDIR:-}" ]; then   # neutral private dir, never /tmp; keep under 5 GB, delete after each run
  mkdir -p -- "$AX_CACHE"
  OUTDIR=$(mktemp -d "$AX_CACHE/matrix.XXXXXX")
fi
TIMEOUT=${TIMEOUT:-25}          # seconds per run; the kernel halts after the banner, so we kill it
MEM=${MEM:-256M}
QEMU=${QEMU:-qemu-system-x86_64}
OVMF_CODE=${OVMF_CODE:-/usr/share/edk2/x64/OVMF_CODE.4m.fd}
OVMF_VARS=${OVMF_VARS:-/usr/share/edk2/x64/OVMF_VARS.4m.fd}
BANNER=${BANNER:-Axiovarn kernel booted}
LIMINE_LINE=${LIMINE_LINE:-info}  # info|required: Limine header "(x86-64, FW)" only prints when the ISO menu timeout is nonzero
RUNS=${RUNS:-1}                 # repeats per cell

case "$ISO$OUTDIR" in /dev/*|*nvme*) echo "matrix: refusing device path" >&2; exit 2;; esac
[ -f "$ISO" ] || { echo "matrix: ISO not found: $ISO" >&2; exit 2; }
[ -f "$OVMF_CODE" ] && [ -f "$OVMF_VARS" ] || { echo "matrix: OVMF not found" >&2; exit 2; }
command -v "$QEMU" >/dev/null || { echo "matrix: no $QEMU" >&2; exit 2; }
mkdir -p "$OUTDIR"; TMP=$(mktemp -d -p "$OUTDIR"); trap 'rm -rf "$TMP"' EXIT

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
    [ -n "${KEEP_RAW:-}" ] || rm -f "$raw"
    want="x86-64, $fw)"; other=BIOS; [ $fw = BIOS ] && other=UEFI
    rg -qF "$want" "$clean" && lim=ok || lim=MISSING
    rg -qF "x86-64, $other)" "$clean" && oth=PRESENT || oth=absent
    rg -qF "$BANNER" "$clean" && ban=ok || ban=MISSING
    kfw=$(rg -o 'Axiovarn firmware: (\S+)' -r '$1' "$clean" | head -1)
    exp=BIOS; [ $fw = UEFI ] && exp=UEFI64
    if [ -z "$kfw" ]; then kres="MISSING"          # required: kernel must report its firmware
    elif [ "$kfw" = "$exp" ]; then kres="ok($kfw)"
    else kres="BAD($kfw)"; fi
    res=PASS
    { { [ "$lim" = ok ] || [ "$LIMINE_LINE" = info ]; } && [ "$oth" = absent ] && [ "$ban" = ok ] && [[ $kres == ok* ]]; } || res=FAIL
    # The kernel halts after the banner, so the only healthy end is our timeout kill (rc 124). Any other status
    # (0 = -no-reboot after a triple fault or reset, 1 = QEMU failed, 137 = needed SIGKILL, signal) is a FAIL even if the banner was printed.
    [ "$qrc" = 124 ] || res=FAIL
    [ "$res" = FAIL ] && fail=1
    printf '%-5s %-4s %-3s %-9s %-9s %-9s %-8s %s (qemu rc=%s)
' "$fw" "$accel" "$i" "$lim" "$oth" "$ban" "$kres" "$res" "$qrc"
  done
 done
done
echo "logs: $OUTDIR/*.log (cleaned; set KEEP_RAW=1 to keep *.raw.log)"
exit $fail
