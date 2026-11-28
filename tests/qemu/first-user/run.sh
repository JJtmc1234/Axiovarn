#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# QEMU test for ax_first_user_boot (T043, L05-W13). Usage: run.sh CASE ELF
#   CASE: ok | exit7 | fault | bad_magic | et_dyn | entry_kernel | entry_noncanon | truncated | no_load | null_image | no_thread | default_policy_unseeded
# Builds the committed HEAD of THIS checkout (git archive) with kernel/core/main.c replaced by tests/qemu/first-user/main.c, flags
# -DAX_FIRST_USER_BOOT -DAX_SCHED_BOOT -DAX_EXEC_ENABLE -DAX_EXEC_INSECURE_AT_RANDOM -DAX_BOOT_TEST=1, mutates the ELF per CASE,
# DEFAULT = REAL mode (dispatcher + W10 boot exit slot, -DAX_SYSCALL_BOOT -DAX_TEST_BUILD, no test hook); AX_FU_REAL=0 = secondary test-hook set.
# boots QEMU/KVM headless (UEFI; AX_QEMU_BIOS=1 for plain BIOS), 30 s timeout. rc 124 is a FAILURE (hang). Prints `case rc`.
# Verdict per case = expected rc (ok 33, all others 35) AND a case-specific serial line. exit 1 on mismatch. fault = "kernel panics on a user fault, does not survive".
# Hygiene: private mktemp -d under ${AX_QEMU_WORK:-~/.cache/axiovarn/first-user}, removed on exit (AX_QEMU_KEEP=1 keeps it).
set -euo pipefail
[ $# -eq 2 ] || { sed -n '3,4p' "$0" | sed 's/^# \{0,1\}//'; exit 64; }
case=$1; elf=$(readlink -f "$2"); [ -f "$elf" ] || { echo "run.sh: missing ELF" >&2; exit 66; }
root=$(cd "$(dirname "$0")/../../.." && pwd)
base=${AX_QEMU_WORK:-${AX_CACHE:-$HOME/.cache/axiovarn}/first-user}
case $base in /tmp/*) echo "run.sh: refusing /tmp" >&2; exit 64;; esac
mkdir -p "$base"; work=$(mktemp -d "$base/run.XXXXXX")
if [ "${AX_QEMU_KEEP:-0}" = 1 ]; then echo "run.sh: keeping work dir $work" >&2
else trap 'rm -rf "${work:?}"' EXIT; trap 'exit 130' INT; trap 'exit 143' TERM; fi
git -C "$root" archive HEAD kernel boot scripts tests/boot/include | tar -x -C "$work"
cp "$root/tests/qemu/first-user/main.c" "$work/kernel/core/main.c"
# mutate the ELF for the negative controls (little-endian header fields: e_type @16, e_entry @24, e_phoff @32, e_phnum @56)
python3 -I - "$case" "$elf" "$work/mut.elf" <<'PY'
import sys, struct
case, src, dst = sys.argv[1:4]; b = bytearray(open(src, 'rb').read())
phoff = struct.unpack_from('<Q', b, 32)[0]; phnum = struct.unpack_from('<H', b, 56)[0]
if case == 'bad_magic': b[0] = 0x7e
elif case == 'et_dyn': struct.pack_into('<H', b, 16, 3)
elif case == 'entry_kernel': struct.pack_into('<Q', b, 24, 0xffffffff80001000)
elif case == 'entry_noncanon': struct.pack_into('<Q', b, 24, 0x0001000000000000)
elif case == 'truncated': b = b[:0x120]
elif case == 'no_load':
    for i in range(phnum): struct.pack_into('<I', b, phoff + 56 * i, 0)   # every program header -> PT_NULL
elif case not in ('ok', 'exit7', 'fault', 'null_image', 'no_thread', 'default_policy_unseeded'): sys.exit('unknown case ' + case)
open(dst, 'wb').write(b)
PY
"$root/scripts/embed-elf.py" "$work/mut.elf" "$work/kernel/exec/selftest_elf.c" ax_selftest_elf 2>"$work/embed.err" || {
  # truncated/garbled files may be refused by embed-elf's own checks: fall back to a raw array so the KERNEL sees the bad input
  python3 -I - "$work/mut.elf" "$work/kernel/exec/selftest_elf.c" <<'PY'
import sys
b = open(sys.argv[1], 'rb').read()
open(sys.argv[2], 'w').write('const unsigned char ax_selftest_elf[] = {' + ','.join(str(x) for x in b) + '};\nconst unsigned long ax_selftest_elf_len = %d;\n' % len(b))
PY
}
cflags="-DAX_FIRST_USER_BOOT -DAX_SCHED_BOOT -DAX_EXEC_ENABLE -DAX_EXEC_INSECURE_AT_RANDOM -DAX_BOOT_TEST=1"
[ "$case" = null_image ] && cflags="$cflags -DAX_FU_TEST_NULL_IMAGE"
[ "$case" = no_thread ] && cflags="$cflags -DAX_FIRST_USER_TEST_FAIL_THREAD"
if [ "$case" = default_policy_unseeded ]; then cflags=${cflags/-DAX_EXEC_INSECURE_AT_RANDOM/}; cflags="$cflags -DAX_FU_TEST_NO_RNG_BOOT"; fi
real=${AX_FU_REAL:-1}   # DEFAULT 1 = REAL dispatcher + W10 boot ops (boot exit slot is in main), no test hook; AX_FU_REAL=0 = secondary hook set
[ "$real" = 1 ] && cflags="$cflags -DAX_SYSCALL_BOOT -DAX_TEST_BUILD -DAX_FU_REAL_BOOT_OPS"
cflags="$cflags ${AX_QEMU_EXTRA_CFLAGS:-}"
cd "$work"
make -f kernel/Makefile.inc BUILD="$work/build" CFLAGS="$cflags" "$work/build/kernel.elf" >"$work/build.log" 2>&1 || { tail -5 "$work/build.log" >&2; echo "run.sh: build failed" >&2; exit 2; }
echo "build.log warning lines: $(rg -c 'warning:' "$work/build.log" || echo 0)"
BUILD="$work/build" BOOT_TIMEOUT=0 scripts/mkiso.sh KERNEL="$work/build/kernel.elf" OUT="$work/build/axiovarn.iso" >/dev/null
set +e
if [ "${AX_QEMU_BIOS:-0}" = 1 ]; then
  accel=tcg; [ -w /dev/kvm ] && accel=kvm
  : > "$work/serial.log"
  timeout 30 qemu-system-x86_64 -machine q35 -m 256M -smp 1 -accel $accel -cpu host -display none -no-reboot \
      -serial "file:$work/serial.log" -cdrom "$work/build/axiovarn.iso" -boot d -device isa-debug-exit,iobase=0xf4,iosize=0x04
else
  timeout 30 scripts/run-qemu.sh --iso "$work/build/axiovarn.iso" --display none --serial-file "$work/serial.log"
fi
rc=$?
set -e
echo "case $case qemu exit status: $rc (33 = pass, 35 = fail, 124 = HANG = FAIL)"
S=$(sed 's/\x1b\[[0-9;?=]*[A-Za-z]//g' "$work/serial.log" | tr -d '\r')
echo "$S" | rg -a '^(AXV-TEST|#|init:|syscall:|first_user|PANIC|EXCEPTION|RIP=|CR2|AXIOVARN PANIC|\[WARN)' || true
# VERDICT: rc AND a case-specific serial line, so an accidental rc 35 (or 33) for the wrong reason cannot pass. (Exception text may come
# doubled char by char on serial: only stable fields RIP= / CS= are matched for the fault case.)
want_rc=35; pat=''; pat2=''
case $case in
  ok)       want_rc=33; pat='^init: hello$'; [ "$real" = 1 ] && pat2='^init: exit 0$' ;;
  exit7)    pat='^# init exit status 7, hello=1$'; [ "$real" = 1 ] && pat='^init: exit 7$' ;;
  fault)    pat='CS *= *0000000000000023' ;;            # kernel panics on a ring-3 fault (CS=0x23): it does NOT survive it
  null_image) pat='^first_user: failed -22$' ;;
  no_thread) pat='^first_user: failed -12$' ;;
  default_policy_unseeded) pat='^first_user: failed -11$' ;;
  *)        pat='^first_user: failed -8$' ;;
esac
bad=''
[ "$rc" = "$want_rc" ] || bad="rc $rc != $want_rc"
echo "$S" | rg -aq -- "$pat" || bad="$bad; missing serial line /$pat/"
if [ "$case" = ok ] && [ "$real" != 1 ]; then echo "$S" | rg -aq '^AXV-TEST END first_user pass$' || bad="$bad; no END pass"; fi
if [ -n "$pat2" ]; then echo "$S" | rg -aq -- "$pat2" || bad="$bad; missing serial line /$pat2/"; fi
if [ "$real" = 1 ]; then echo "$S" | rg -aq '^syscall: boot ops installed' || bad="$bad; boot ops not installed"; if echo "$S" | rg -aq '^# init exit status'; then bad="$bad; test hook ran in REAL mode"; fi; fi
if [ -z "$bad" ]; then echo "VERDICT $case: PASS"; exit 0; else echo "VERDICT $case: FAIL ($bad)"; exit 1; fi
