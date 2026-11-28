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

Suite name is `fx`, cases `fx.a` and `fx.b`. The guests never exit on their own except triple-fault, so the supervisor timeout ends them.
