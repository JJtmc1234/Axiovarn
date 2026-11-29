<!-- SPDX-License-Identifier: MIT -->
# Prototype milestones M1 to M5 (authoritative, CCO, 2026-11-29)

Goal (CEO directive): an interactive Axiovarn in QEMU: bootable ISO, shell on the serial console, keyboard and serial input, ring 3, root filesystem, executable loading, basic Unix commands, process creation, persistent storage where ready. This file is the single source for the gate wording and marker strings. A gate that does not exist yet is SKIP (gate runner exit 10), never PASS.

## Marker convention
Each milestone starts with `AXV-TEST BEGIN proto.<m>` (exactly one per suite; axv_parse counts cases only between BEGIN and END). Each check prints `AXV-TEST PASS proto.<m>.<name>` or `AXV-TEST FAIL proto.<m>.<name>` on the serial console. Each milestone ends with `AXV-TEST END proto.<m> pass=<P> fail=<F> skip=<S>`. The guest exits 33 on pass and 35 on fail (existing harness contract). The gate runner reads the serial log only; it never trusts a marker it did not read from the guest. Every gate needs a negative control that must FAIL (broken image, missing file, wrong expected text).

## Milestones
| ID | What the guest does | Required markers | Owner |
|---|---|---|---|
| M1 | Kernel only, no userspace: mounts a tmpfs root, unpacks an UNCOMPRESSED newc initramfs, lists it and cats a file. | proto.m1.mount, proto.m1.unpack, proto.m1.list (listing contains /init and /hello.txt), proto.m1.cat (content equals the fixed text of /hello.txt) | L07 (T051), L06 boot call |
| M2 | /init runs in ring 3 and reads /hello.txt through REAL syscalls (open, read, fstat, close) and writes it to the console. | proto.m2.open, proto.m2.read, proto.m2.write | L05 (T047 S1), L04 (T048) |
| M3 | /init forks, the child execve()s a static program from the rootfs, the parent wait4()s and sees the child's exit status. | proto.m3.fork, proto.m3.exec, proto.m3.wait (status equals the program's fixed exit code) | L05 (T047 S2, T058) |
| M4 | `dash -c 'echo hi'` prints `hi`; toybox `ls /` lists the expected entries. | proto.m4.echo, proto.m4.ls | L05 (T010), L07, L10 (T053) |
| M5 | Interactive dash on the serial console: text typed over serial is answered by the shell. | proto.m5.interactive (typed `echo hi`, expect `hi`) | L03 (T049), L07 (tty), L13 (T059) |

## Rules
- Evidence labels stay honest: HOST-TESTED, MOCK, QEMU-TESTED. A marker printed by a stub is not a pass.
- Interim code (tmpfs shim, interim global fd table) is labelled INTERIM in code and test output and replaced without changing the markers.
- Flags default OFF; the prototype build (`make proto`, L06 and L02) turns them on. The default image must stay byte-identical, or the difference must be labelled and QEMU-evidenced.
- The initramfs is uncompressed newc until L07's inflate has run in a kernel.
- Storage (T055 virtio-blk) is a separate gate and is not required for M1 to M5.
- M5 is interactive, so the guest does not exit by itself. M5 PASS = the host-side expect verdict (typed `echo hi`, expected `hi`, read from the guest's serial output) AND, if the guest prints one, `AXV-TEST PASS proto.m5.interactive`. QEMU's exit status is recorded (as "harness-killed") but not required. A guest-initiated exit 35 or an `AXV-TEST FAIL` marker is a FAIL. Negative controls: no input typed must FAIL, and a wrong expected text must FAIL. M1 to M4 still require their markers AND exit 33.
