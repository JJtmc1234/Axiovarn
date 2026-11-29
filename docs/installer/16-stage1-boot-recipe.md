# Stage 1 boot recipe: a kernel that exits 33 under QEMU

Owner: L09-W11 (T038). Evidence: **QEMU runs** on main cc7178f8, KVM host, 2026-11-28. Scratch only, nothing in the tree changes.

## Which kernel exits 33

Only a kernel built with `-DAX_BOOT_TEST=1` ("test kernel"). `bootcheck_finish()` (kernel/core/bootcheck.c) runs the `boot` suite,
prints `AXV-TEST END boot pass=N fail=0 skip=M`, then `ax_debug_exit(AX_EXIT_PASS)`: `outl(0xf4, 0x10)`. QEMU's isa-debug-exit
turns that into exit status `(0x10<<1)|1 = 33`. Any failed case writes 0x11 = **35**. A panic in a test kernel also gives 35.
The **normal** kernel (no flag) never writes port 0xf4: it boots, prints its banner and idles, so QEMU runs until the caller's
`timeout` (**124**). Exit 33 therefore needs both the test kernel and an `isa-debug-exit,iobase=0xf4,iosize=0x04` device.

## Build the test kernel into scratch (tree untouched)

```sh
cd <repo>                                   # any worktree at or after cc7178f8
S=$(mktemp -d -p ~/.cache/axiovarn/scratch t038.XXXXXX)
make BUILD=$S/test CONFIG=$S/config CFLAGS=-DAX_BOOT_TEST=1 defconfig      # writes only $S/config
BOOT_TIMEOUT=0 make BUILD=$S/test CONFIG=$S/config ISO=$S/test/axiovarn.iso CFLAGS=-DAX_BOOT_TEST=1 iso
# kernel: $S/test/kernel.elf   (ELF, ~1.1 MB)    ISO: $S/test/axiovarn.iso
```
Both commands exit 0 (clang + ld.lld). `git status` stayed clean. `BOOT_TIMEOUT=0` removes the Limine menu
timeout (the stock config waits 3 s). Kernel only, no ISO: replace `iso` with `$S/test/kernel.elf`. Remove with
`rm -rf -- "${S:?}"` when done. Do not use `make test-iso`: it builds into `build/test` inside the tree.

A prebuilt copy exists for read-only use (built from cc7178f8, regenerate if main moved):
`~/.cache/axiovarn/scratch/w11-t038-kernels/test/kernel.elf` (sha256 fbfe6af7f6c4294c825b300bde0247efb41c8eae4e93420e141a4ec91ecd1194),
`.../normal/kernel.elf` (no debug exit), `.../test/axiovarn.iso`. Copy them, do not write there.

## Limine config on a disk image

`boot/limine.conf` already works: `protocol: limine`, `path: boot():/boot/kernel.elf`. `boot()` is the partition Limine was
loaded from, so on an ESP image put `limine.conf` at the ESP root (or `/boot/limine/`, `/EFI/BOOT/`) and the kernel at
`/boot/kernel.elf`. It needs `serial: yes` to log to COM1. The test kernel has **no UEFI-only assumption**: it prints
`Axiovarn firmware: BIOS` under SeaBIOS and `UEFI64` under OVMF, the `fb_present` case is a SKIP (not a fail) with no
framebuffer, and RSDP absence is a skip too. (Limine on the ISO path was tested; a Limine-on-GPT-disk boot was **not**,
that is the mkimage work.)

## Reproduce: expected exit codes (ISO path, run in QEMU)

UEFI, through the project script (it always adds isa-debug-exit and `-display none`):
```sh
timeout -s TERM -k 5 60 scripts/run-qemu.sh --iso $S/test/axiovarn.iso --serial-file $S/uefi.serial --headless; echo $?   # 33
grep -a 'AXV-TEST END boot' $S/uefi.serial     # AXV-TEST END boot pass=N fail=0 skip=M   (plus: Axiovarn firmware: UEFI64)
```
BIOS (run-qemu.sh is UEFI-only and refuses `-drive`/`-cdrom`, so call QEMU directly, SeaBIOS is QEMU's default):
```sh
timeout -s TERM -k 5 60 qemu-system-x86_64 -machine q35 -m 256M -smp 1 -display none -no-reboot \
  -serial file:$S/bios.serial -device isa-debug-exit,iobase=0xf4,iosize=0x04 -cdrom $S/test/axiovarn.iso -boot d; echo $?   # 33
grep -a 'firmware: BIOS\|AXV-TEST END boot' $S/bios.serial   # BIOS ; pass=8 fail=0 skip=0
```
| kernel | firmware | observed exit | serial |
|---|---|---|---|
| test | UEFI (OVMF) | 33 | `Axiovarn firmware: UEFI64`, AXV-TEST suites, `END boot` fail=0 |
| test | BIOS (SeaBIOS) | 33 | `Axiovarn firmware: BIOS`, `AXV-TEST END boot pass=8 fail=0 skip=0` |
| normal | UEFI | 124 (timeout, never 33) | banner, `Axiovarn fb: 1280x800 bpp=32`, then idle |
| normal | BIOS | 124 | `Axiovarn firmware: BIOS`, then idle |

`coredumpctl list --since -10min`: no entries. Only exit 33 is a pass; 124, 1, 35, 0 and anything else fail.

## For W06/W07 (disk boot test)

- Use the **test** kernel in the image. A normal kernel on the same image is a built-in negative control (expect 124, not 33).
- The test kernel doesn't read the disk, so adding `-drive if=none,id=d,format=raw,file=IMG -device virtio-blk-pci,drive=d,bootindex=0`
  only needs the disk present. UEFI: add the OVMF pflash drives as run-qemu.sh does (CODE readonly, a **copy** of VARS in scratch).
  run-qemu.sh refuses `-drive`, so it cannot boot a disk image today: call QEMU directly (same flags, `-display none`, serial file,
  `timeout`, check the real exit code) inside the test helper (L09 ruling: no new run-qemu.sh option).
- Not verified: boot from a GPT disk image with Limine (UEFI or BIOS). The recipe above is proven for ISO boot only.
- Use `-no-reboot` so a firmware boot failure does not loop; a failed boot then ends in 124 or a firmware stop, never 33.

## Limine on a GPT disk image, virtio-blk (done by hand, run in QEMU, 2026-11-28)

Image file only (no sudo, no mount, no loop device, no device node). `$S` = private dir under `~/.cache/axiovarn/scratch`,
`$K` = test `kernel.elf` from above, `$L=/usr/share/limine`, `$O=2097152` (ESP start sector 4096 x 512).
```sh
truncate -s 64M $S/disk.img
sgdisk -o -n 1:2048:+1M -t 1:ef02 -c 1:biosboot  -n 2:0:+48M -t 2:ef00 -c 2:ESP  -n 3:0:0 -t 3:8300 -c 3:rootfs $S/disk.img
#  1 start 2048 1 MiB EF02 | 2 start 4096 48 MiB EF00 | 3 start 102400 14 MiB 8300
I="$S/disk.img@@2097152"
mformat -i $I -F -T 98304 -v AXESP ::                       # FAT32, 98304 sectors = 48 MiB
mmd   -i $I ::/EFI ::/EFI/BOOT ::/boot ::/boot/limine
mcopy -i $I $L/BOOTX64.EFI        ::/EFI/BOOT/BOOTX64.EFI
mcopy -i $I boot/limine.conf      ::/boot/limine/limine.conf   # unchanged, boot():/boot/kernel.elf, timeout 3
mcopy -i $I $K                    ::/boot/kernel.elf
mcopy -i $I $L/limine-bios.sys    ::/boot/limine/limine-bios.sys
limine bios-install $S/disk.img   # "Autodetected partition 1 as BIOS boot partition", stage 2 at 0x100000, rc 0
```
Boot (`C=/usr/share/edk2/x64`; UEFI adds two pflash drives and uses a **copy** of the VARS file, BIOS omits them):
```sh
cp $C/OVMF_VARS.4m.fd $S/vars.fd
timeout -s TERM -k 5 90 qemu-system-x86_64 -machine q35,accel=kvm -cpu host -m 256M -smp 1 -display none -no-reboot \
  [UEFI only: -drive if=pflash,format=raw,unit=0,readonly=on,file=$C/OVMF_CODE.4m.fd -drive if=pflash,format=raw,unit=1,file=$S/vars.fd] \
  -drive if=none,id=d0,format=raw,file=$S/disk.img -device virtio-blk-pci,drive=d0,bootindex=0 \
  -serial file:$S/run.serial -device isa-debug-exit,iobase=0xf4,iosize=0x04; echo $?
```
| image | firmware | exit | serial |
|---|---|---|---|
| good | UEFI | **33** | `Axiovarn firmware: UEFI64`, `AXV-TEST END boot pass=8 fail=0 skip=0` |
| good | BIOS | **33** | `Limine 12.9.4 (x86-64, BIOS)`, `Loading executable boot():/boot/kernel.elf`, `firmware: BIOS`, `pass=8 fail=0 skip=0` |
| ESP zeroed (64 sectors from sector 4096) | UEFI | 124 | `BdsDxe: No bootable option or device was found.` |
| ESP zeroed | BIOS | 124 | serial log empty (not evidence by itself); see the QEMU monitor check below |

Answers: **`boot():/boot/kernel.elf` resolves on the ESP**, on both UEFI and BIOS, with `limine.conf` at `/boot/limine/limine.conf`
and `limine-bios.sys` at `/boot/limine/limine-bios.sys`. A separate BIOS boot partition (EF02, 1 MiB) is what `limine bios-install`
used on this GPT disk; it needs no `/boot/limine` copy beyond `limine-bios.sys`. Timeout 124 is `timeout -s TERM -k 5`; the corrupt-ESP
negative control is never 33. Not tested: a GPT without the EF02 partition, a protective-MBR-less image, secure boot.

BIOS negative control, what proves QEMU started and the guest did not boot (run in QEMU, same zeroed-ESP image, KVM, 8 s after start,
`-monitor unix:SOCK,server,nowait`): `info status` printed `VM status: running` (QEMU alive, not exited, no 33) and `info blockstats`
printed `d0 ... Read: 1594368 bytes, 236 operations` (SeaBIOS and Limine stage 1/2 really read the virtio disk). So the firmware ran and
read the disk, then the guest never reached the kernel (no serial output, no exit 33) and sat until the timeout. This is **weak**: it does
not say *where* Limine stopped (on-screen error text is not visible with `-display none`), and an infinite loop elsewhere would look the same.
It rules out "QEMU never started" and "disk never read"; the verdict stays "exit is not 33". Pair it with the positive control on the same
command line returning 33.
