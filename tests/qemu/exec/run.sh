#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# QEMU test for the ELF loader (T008, L05-W13): boots a kernel that loads an embedded static musl ELF into a
# fresh address space, asserts page flags (incl. NX, with a negative control), enters ring 3 and judges the
# program by its output and exit status (isa-debug-exit: 33 = pass, 35 = fail).
#
# Usage: tests/qemu/exec/run.sh [HELLO.elf]
#   HELLO.elf  optional prebuilt static MUSL hello. Without it tests/qemu/exec/build-hello.sh builds one from
#              this checkout's userspace/tests/hello.c (pinned musl, nothing binary committed). An ELF with glibc
#              strings is refused (exit 65).
# Source of the kernel under test: `git archive HEAD kernel boot scripts tests/boot/include` of THIS checkout (committed state only),
# unpacked into the work dir; kernel/core/main.c is replaced there by tests/qemu/exec/main.c. No other branch is
# used, no W12/W10/W01/L04 overlay: all of that is in main.
# Env: AX_QEMU_BIOS=1            legacy BIOS boot (plain qemu, no OVMF) instead of UEFI
#      AX_QEMU_FPU_OFF=1         negative control: ld --wrap routes ax_cpu_fpu_init() to a no-op (overlay file in
#                                the work dir): the first SSE instruction of musl must #UD
#      AX_QEMU_PANIC_REF=<ref>   overlay kernel/core/panic.c from that ref. NOT needed on current main (its panic.c has
#                                AX_BOOT_TEST: use AX_QEMU_EXTRA_CFLAGS=-DAX_BOOT_TEST=1 alone). Only for older trees that lack
#                                AX_BOOT_TEST (panic then halts: rc 124). The script checks the overlay really
#                                differs from the archived file and refuses (exit 70) if it had no effect.
#      AX_QEMU_BASE_CFLAGS=...   replace the default "-DAX_ARCH_MM_SELFTEST=1" (runs the mm_nx suite first). Do NOT add
#                                -DAX_ARCH_ENABLE_INTERRUPTS=1 yet: with it, 2 of 11 runs on main took a kernel #GP at the
#                                iretq of isr_common (RIP in isr.S) after hello.write_count (interrupt returning to ring 3)
#      AX_QEMU_DEFAULT_POLICY=1  build WITHOUT -DAX_EXEC_INSECURE_AT_RANDOM (default policy: an unseeded boot must fail the exec)
#      AX_QEMU_EXTRA_CFLAGS=...  appended (e.g. -DAX_BOOT_TEST=1 -DAX_FPU_SELFTEST=1)
#      AX_QEMU_WORK=<dir>        work dir, PARENT dir for the private per-run dir (default ~/.cache/axiovarn/exec-qemu; never /tmp, never deleted); AX_QEMU_KEEP=1 keeps the run dir
# QEMU only, no disks, 60 s timeout.
set -euo pipefail
[ $# -le 1 ] || { sed -n '5,8p' "$0" | sed 's/^# \{0,1\}//'; exit 64; }
root=$(cd "$(dirname "$0")/../../.." && pwd)
# Hygiene: AX_QEMU_WORK (caller's dir, or the shared default) is only a PARENT; this run gets its own private mktemp -d under it and
# removes only that on EXIT/INT/TERM (AX_QEMU_KEEP=1 keeps it and prints the path). The caller's dir itself is never deleted.
base=${AX_QEMU_WORK:-${AX_CACHE:-$HOME/.cache/axiovarn}/exec-qemu}
case $base in /tmp/*) echo "run.sh: refusing to use /tmp" >&2; exit 64;; esac
mkdir -p "$base"; work=$(mktemp -d "$base/run.XXXXXX")
if [ "${AX_QEMU_KEEP:-0}" = 1 ]; then echo "run.sh: keeping work dir $work" >&2
else trap 'rm -rf "${work:?}"' EXIT; trap 'exit 130' INT; trap 'exit 143' TERM; fi
if [ $# -eq 1 ]; then elf=$(readlink -f "$1"); [ -f "$elf" ] || { echo "run.sh: missing input" >&2; exit 66; }
else elf=$work/hello.elf
  if ! "$root/tests/qemu/exec/build-hello.sh" "$elf" >"$work/hello-build.log" 2>&1; then
    cat "$work/hello-build.log" >&2
    if rg -q '\.axv-owner' "$work/hello-build.log"; then
      echo "run.sh: the musl cache dir holds a sysroot that userspace/musl/build.sh did not create (no .axv-owner marker): build.sh refuses to touch it, and so do I. Either set AX_MUSL_WORK to a fresh empty directory, or remove/move the old sysroot yourself. Nothing is deleted automatically." >&2
    fi
    exit 66
  fi
fi
glibc_hits=$(strings -a "$elf" | rg -c 'GNU C Library|glibc' || true)   # not rg -q: SIGPIPE + pipefail would hide a hit
if [ "${glibc_hits:-0}" -gt 0 ]; then
  echo "run.sh: $elf contains glibc strings: not a musl build, refusing" >&2; exit 65
fi
git -C "$root" archive HEAD kernel boot scripts tests/boot/include | tar -x -C "$work"
for need in kernel/arch/x86_64/arch_init.c kernel/arch/x86_64/usermode.c kernel/mm/map.c kernel/exec/exec.c; do
  [ -f "$work/$need" ] || { echo "run.sh: $need missing from HEAD" >&2; exit 66; }
done
cp "$root/tests/qemu/exec/main.c" "$work/kernel/core/main.c"
"$root/scripts/embed-elf.py" "$elf" "$work/kernel/exec/selftest_elf.c" ax_selftest_elf
if [ -n "${AX_QEMU_PANIC_REF:-}" ]; then
  cp "$work/kernel/core/panic.c" "$work/panic.c.archived"
  git -C "$root" show "$AX_QEMU_PANIC_REF:kernel/core/panic.c" > "$work/kernel/core/panic.c" \
    || { echo "run.sh: cannot fetch panic.c from $AX_QEMU_PANIC_REF" >&2; exit 66; }
  if cmp -s "$work/panic.c.archived" "$work/kernel/core/panic.c"; then
    echo "run.sh: overlay had no effect: panic.c from $AX_QEMU_PANIC_REF is identical to HEAD's (drop AX_QEMU_PANIC_REF)" >&2; exit 70
  fi
  echo "overlay: kernel/core/panic.c from $AX_QEMU_PANIC_REF ($(git -C "$root" rev-parse "$AX_QEMU_PANIC_REF^{commit}"))"
fi
pol="-DAX_EXEC_INSECURE_AT_RANDOM"; [ "${AX_QEMU_DEFAULT_POLICY:-0}" = 1 ] && pol=""   # test builds allow INSECURE AT_RANDOM; =1 tests the DEFAULT (refuse)
cflags="-DAX_SELFTEST_EXEC -DAX_EXEC_ENABLE $pol ${AX_QEMU_BASE_CFLAGS--DAX_ARCH_MM_SELFTEST=1} ${AX_QEMU_EXTRA_CFLAGS:-}"
ldflags=""
if [ "${AX_QEMU_FPU_OFF:-0}" = 1 ]; then
  printf '#include <ax/printk.h>\nint __wrap_ax_cpu_fpu_init(void) { printk("# OVERLAY: ax_cpu_fpu_init DISABLED (negative control)\\n"); return 0; }\n' > "$work/kernel/exec/fpu_off_overlay.c"
  ldflags="--wrap=ax_cpu_fpu_init"
fi
cd "$work"
make -f kernel/Makefile.inc BUILD="$work/build" CFLAGS="$cflags" LDFLAGS="$ldflags" "$work/build/kernel.elf" 2>&1 | tee "$work/build.log" | tail -3
echo "build.log warning lines: $(rg -c 'warning:' "$work/build.log" || echo 0)"
BUILD="$work/build" BOOT_TIMEOUT=0 scripts/mkiso.sh KERNEL="$work/build/kernel.elf" OUT="$work/build/axiovarn.iso" >/dev/null
set +e
if [ "${AX_QEMU_BIOS:-0}" = 1 ]; then
  accel=tcg; [ -w /dev/kvm ] && accel=kvm
  : > "$work/serial.log"
  timeout 60 qemu-system-x86_64 -machine q35 -m 256M -smp 1 -accel $accel -cpu host -display none -no-reboot \
      -serial "file:$work/serial.log" -cdrom "$work/build/axiovarn.iso" -boot d \
      -device isa-debug-exit,iobase=0xf4,iosize=0x04
else
  timeout 60 scripts/run-qemu.sh --iso "$work/build/axiovarn.iso" --display none --serial-file "$work/serial.log"
fi
rc=$?
set -e
echo "qemu exit status: $rc (33 = guest pass, 35 = guest fail or AX_BOOT_TEST panic, 124 = timeout/panic halt)"
sed 's/\x1b\[[0-9;?=]*[A-Za-z]//g' "$work/serial.log" | tr -d '\r' | rg -a '^(AXV-TEST|#|hello|EXCEPTION|RIP=|CR[04]=|AXIOVARN PANIC|\*\*\*)' || true
[ "$rc" = 33 ] && rg -q '^AXV-TEST END exec_qemu pass=[0-9]+ fail=0' "$work/serial.log"
