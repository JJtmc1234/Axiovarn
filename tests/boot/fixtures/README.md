<!-- SPDX-License-Identifier: MIT -->
# Boot fixtures (L08-W06)

Build: `tests/boot/fixtures/build.sh [outdir]` (default `tests/boot/fixtures/out/`). Needs GNU as, ld, objcopy only.
Each `<name>.img` is a 512-byte BIOS boot sector. Boot it as a readonly drive on SeaBIOS (UEFI/OVMF will not boot MBR sectors):
`qemu-system-x86_64 -display none -no-reboot -drive format=raw,file=out/pass.img,readonly=on,if=floppy -serial file:serial.log`

| image | serial output | QEMU behavior | expected verdict |
|---|---|---|---|
| pass | BEGIN, PASS a, PASS b, END 2/0/0 | idles in hlt | PASS |
| fail | BEGIN, PASS a, FAIL b, END 1/1/0 | idles | FAIL |
| skip | BEGIN, PASS a, SKIP b, END 1/0/1 | idles | PASS (1 skip) |
| no-end | BEGIN, PASS a | idles | FAIL (missing END) |
| hang | BEGIN, PASS a | busy loop | FAIL (timeout) |
| triple-fault | BEGIN, PASS a | triple fault, QEMU exits rc 0 with -no-reboot (reset loop without it) | FAIL (missing END) |
| partial | BEGIN, PASS a, then `AXV-TEST PA` with no newline | busy loop | FAIL (truncated, no END) |
| badcount | BEGIN, PASS a, END 2/0/0 | idles | FAIL (END counts mismatch) |
| exit-ok | as pass | `outb 0x10,0xF4`: with `-device isa-debug-exit,iobase=0xf4,iosize=0x04` QEMU exits rc 33, else idles | PASS (rc 33 is the success code) |
| exit-fail | as fail | `outb 0x11,0xF4`: QEMU exits rc 35, else idles | FAIL (rc 35) |
| panic-exit | `AXIOVARN PANIC: userspace: /init not found in initramfs`, no AXV-TEST lines | `outb 0x11,0xF4`: rc 35 | negative control (`expect_result=fail`) |
| hello-exit | `init: hello`, no AXV-TEST lines | `outb 0x10,0xF4`: rc 33 | PASS with `expect_exit=debug` |

Suite name is `fx`, cases `fx.a` and `fx.b`. The guests never exit on their own except triple-fault, so the supervisor timeout ends them.
