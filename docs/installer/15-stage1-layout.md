# 15 Stage 1 image layout (T038, owner L09-W03)

Status: DRAFT v2 (BIOS boot partition moved to p1 per L09, based on W04's host test). ESP file paths confirmed by W02.
Evidence levels: the layout table and arithmetic are DESIGN plus an arithmetic check (script in section 8). Nothing here has booted in QEMU.
Scope: disk IMAGE FILES only (T038 brief). No block device is ever opened. Builds on docs/installer/03 (multiboot safety) and 04 (authorization).

## 1. Rules for the image
- Logical sector 512 bytes. Every partition start and size is a multiple of 1 MiB (2048 sectors). The first partition starts at LBA 2048.
- Partition order on disk equals GPT index order: 1, 2, 3, no gaps between them. Index 1 is the BIOS boot partition (L09 decision; W04 showed `limine bios-install` works with it at LBA 2048..4095, stage 2 lands at byte 0x100000 inside it).
- Image size must be a multiple of 1 MiB. Anything else is refused.
- Space after partition 3 is left unallocated (never auto-expanded). The last 1 MiB is kept free for the backup GPT.
- GPT only (no hybrid MBR). The protective MBR is the one sgdisk writes. Limine's BIOS stage 1 goes into the MBR boot code area via `limine bios-install` (W02), which keeps the protective partition entry.

## 2. Table (sector = 512 B, 1 MiB = 2048 sectors)
| idx | GPT name | type GUID | sgdisk code | start | size | purpose |
|---|---|---|---|---|---|---|
| 1 | `BIOSBOOT` | 21686148-6449-6E6F-744E-656564454649 | ef02 | LBA 2048 (1 MiB) | 1 MiB (LBA 2048..4095) | Limine BIOS stage 2 on GPT |
| 2 | `ESP` | C12A7328-F81F-11D2-BA4B-00A0C93EC93B | ef00 | LBA 4096 (2 MiB) | `esp_mib` MiB (default 1024) | FAT32 ESP: Limine, kernel, config |
| 3 | `ROOT` | 7F25C547-6C7D-4307-8637-B347D81CE3BA | (custom GUID) | end of p2 + 1 | `root_mib` MiB (default 64, min 8) | rootfs PLACEHOLDER (no filesystem) |

Start of p(n+1) = start of p(n) + size of p(n), in sectors. Partition GUIDs and the disk GUID are chosen by mkimage; they can be made deterministic from a seed for tests.
Image marker (W04 imgguard): `b"AXIOVARN-IMAGE-V1\n"` at FILE byte offset 0x10000 (LBA 128). That is before LBA 2048 and after the GPT entry array (LBA 2..33), so it overlaps no partition and no GPT structure.

## 3. Size rules
- `min_image_bytes = (1 + 1 + esp_mib + root_mib + 1) MiB` : 1 MiB head, 1 MiB BIOS boot, ESP, root, 1 MiB tail. With the floors (34, 8) that is 45 MiB = 47,185,920 bytes = 92,160 sectors. Smaller images are refused.
- `esp_mib` lower bound: 34 MiB, the enforced floor (L09 ruling). 33 MiB is the hard FAT32 minimum. Measured on this machine (W03, host-tested, mtools `mformat -F -c 1`, 512-byte clusters, scratch images, data cluster count read from the boot sector): 32 MiB gives 64,496 clusters (below the 65,525 FAT32 minimum), 33 MiB gives 66,512, 34 MiB gives 68,528, 36 MiB gives 72,562. WARNING: `mformat -F` returned success for an 8 MiB image too, but the result is a broken filesystem (negative data cluster count), so mkimage must enforce the floor itself and not trust mformat's exit code.
- `root_mib` lower bound 8 (so the 4 KiB header block and the tail sentinel never overlap and a shrink is detectable).
- Upper bound: tests use small sparse images. The tool caps the image size (W01/W08); this document does not set a cap.

## 4. Backup GPT (512-byte sectors, 128 entries of 128 bytes = 32 sectors)
With `T` = total sectors = image_bytes / 512:
- primary header LBA 1, primary entry array LBA 2..33, first usable LBA 34 (sgdisk aligns the first partition to 2048 here by explicit start).
- backup entry array LBA `T-33 .. T-2`, backup header LBA `T-1`, last usable LBA `T-34`.
- Partition 3 must end at or before `T-34`. With the 1 MiB tail rule it always does.

## 5. Worked examples (checked by the script in section 8)
Default (`esp_mib=1024, root_mib=64`): T = 2,234,368 sectors (1,143,996,416 bytes), last usable 2,234,334, backup header 2,234,367.
| idx | first LBA | last LBA | size |
|---|---|---|---|
| 1 | 2048 | 4095 | 1 MiB |
| 2 | 4096 | 2,101,247 | 1024 MiB |
| 3 | 2,101,248 | 2,232,319 | 64 MiB |

Smallest image mkimage accepts (`esp_mib=34, root_mib=8`, minimum 1 + 1 + 34 + 8 + 1 = 45 MiB): T = 92,160 sectors (47,185,920 bytes), last usable 92,126, backup header 92,159.
| idx | first LBA | last LBA | size |
|---|---|---|---|
| 1 | 2048 | 4095 | 1 MiB |
| 2 | 4096 | 73,727 | 34 MiB |
| 3 | 73,728 | 90,111 | 8 MiB |
(2,015 sectors are unallocated between LBA 90,111 and the last usable LBA.)

## 6. Rootfs placeholder (partition 3)
Purpose: a recognisable, harmless partition so the image has the final shape (ESP + BIOS boot + root). The guest does not read it in stage 1 (L07's virtio-blk and rootfs are not in yet). It contains NO filesystem and must never be mistaken for one.
Constants (partition-relative offsets, bytes):
| offset | length | value |
|---|---|---|
| 0 | 16 | `b"AXIOVARN-ROOTFS\0"` (magic) |
| 16 | text | `b"placeholder=1\nversion=1\nlabel=axiovarn-root\n"`, zero padded up to byte 511 |
| 512 | 3584 | zero (end of the 4096-byte header block) |
| 4096 .. size-17 | rest | zero (sparse in the image file) |
| size-16 | 16 | `b"AXV-ROOTFS-END!!"` (tail sentinel; a shrink or overrun that clips it is detected) |
- GPT name `ROOT`; the in-partition label text is `axiovarn-root` (a label line, not a filesystem label).
- Type GUID `7F25C547-6C7D-4307-8637-B347D81CE3BA` is made up (random, not allocated by anyone). It is the "Axiovarn rootfs placeholder" type; later stages may keep it for the real rootfs or introduce a new GUID and bump `version`.
- Code: `tools/installer/rootfs_placeholder.py`: `root_populate(path, partition)` writes exactly the header block and tail sentinel inside the partition range of the image file; `check(path, partition)` returns a list of problems (empty means the placeholder is intact). `detect.py` classifies a matching partition as `AXIOVARN_OWN` (type GUID and magic both match); anything else with this type GUID is `UNKNOWN`.
- Refusals in `root_populate`: not a regular file, symlink, path under /dev, /sys or /proc, range outside the file, range not equal to the partition table entry, size below 8 MiB.

## 7. ESP and boot files (W02 owns; CONFIRMED by W02, code fd87912a on agent/L09-W02-T038, not re-run by W03)
Mirrors `scripts/mkiso.sh` so the same `boot/limine.conf` works (`path: boot():/boot/kernel.elf`):
- `/EFI/BOOT/BOOTX64.EFI` (UEFI fallback path; Limine from /usr/share/limine)
- `/boot/kernel.elf`
- `/boot/limine/limine.conf`
- `/boot/limine/limine-bios.sys` (BIOS stage 2 source; on GPT `limine bios-install` needs the BIOS boot partition p1 and puts stage 2 at byte 0x100000 inside it, per W04)
FAT32 volume label `AXESP`. Optional: `/boot/initramfs.cpio.gz`. `limine.conf` is NOT at the ESP root. `limine bios-install` needs only an EF02 partition (>= 64 KiB, 1 MiB here) which it fills with stage 2, stage 1 in MBR bytes 0..439, and `limine-bios.sys` on a partition filesystem (the ESP).
This is a fresh image, so using the shared fallback path `EFI/BOOT` does not conflict with INV-29. Installing onto a REAL existing ESP is out of scope here and follows doc 06 (own directory only).

## 8. Check and evidence
- Arithmetic of section 5 was computed with a short script (host only): sector counts above are `start + size_in_sectors - 1`; tail `T-34`.
- W12 builds an independent size/offset oracle from this document; any difference between this document and the real tool is a finding.
- Evidence levels: layout table DESIGN; arithmetic HOST-CHECKED; rootfs placeholder code and tests HOST-TESTED (see REPORT.md); nothing QEMU.
- `limine bios-install` (Limine 12.x from /usr/bin/limine) was run by W04 on sgdisk-made images (BIOS boot at p1) and by W03 on scratch images for BOTH orders (BIOS boot p1, and ESP p1 + BIOS boot p2): both report "BIOS stages installed successfully". That is a tool-level result only: the BIOS boot itself is not tested, and W03 did not reproduce W04's finding that p1 is REQUIRED. Order p1 = BIOSBOOT is kept as the decision. HOST-TESTED, not QEMU.
- The image marker `AXIOVARN-IMAGE-V1` at 0x10000 is untouched by bios-install (W04, host-tested).
- `tests/installer/unit/test_rootfs_placeholder_w03.py` (9 tests, pass, HOST-TESTED, scratch image files made with sgdisk): layout matches section 5 for the 34/8 image; populate then check; writes confined to partition 3 (at most 4096+16 bytes change); detect.py classifies the populated partition as AXIOVARN_OWN and an unpopulated one as UNKNOWN; sentinel catches clipping, magic catches corruption; refusals (range off the GPT entry, outside the file, below 8 MiB, /dev, /proc, symlink, directory, wrong type GUID, damaged GPT). The T015 suite (19 tests) still passes with the detect.py change. A missing sgdisk fails the run.
- Not covered: whether `sgdisk` accepts the explicit starts and custom GUID exactly as above (W01 owns it); real FAT32 minimum (W02); any boot result (W06, W07).

## 9. Name-swap (TOCTOU) status and fail-closed gates (honest)
Stated plainly, with evidence levels. "Closed" means a swap of the file name after the check cannot redirect the write; "narrowed" means the window is smaller but still exists.
| step | status | how | evidence |
|---|---|---|---|
| sgdisk in mkimage (W01) | CLOSED for sgdisk only | sgdisk is run on `/proc/self/fd/N` of the fd mkimage opened, so it works on that inode even if the name is swapped afterwards | host-tested by W01 (the tool's own output names the fd path); source: `tools/installer/mkimage.py` docstring, W01 commit 910d400e |
| mtools and `limine bios-install` (W02 espdeploy), and the rootfs placeholder step (W03) | NARROWED, NOT CLOSED | these steps are handed the PATH. `imgguard.check_still_same(path, ident)` runs immediately before each tool call; a swap between that check and the tool's own open is still possible | design plus host tests of the check; no test can prove the race closed. Do not claim more. |
| espdeploy gate (W02, commit f1d0c106) | FAIL-CLOSED | before every write it requires the image marker (and the ident when given), re-checked before each tool call; refuses `@@` and a leading `:` in the path; the ESP range must equal the image's own GPT EFI System entry (type GUID, start and size), sizes >= 34 MiB; caps and timeouts | host-tested by W02 (tests/installer/unit/test_espdeploy.py); read by W03 from the code at f1d0c106, not re-run |
| `rootfs_placeholder.root_populate` (W03) | NARROWED, NOT CLOSED, FAIL-CLOSED on proof | validates the path (regular file, no symlink, not under /dev, /sys, /proc), reads the GPT and requires partition 3 with the placeholder type GUID and an exact range match, requires `imgguard.IMAGE_MARKER` at `imgguard.MARKER_OFFSET` (O_PATH-pinned read, as espdeploy), and accepts mkimage's `ident` (checked with `imgguard.check_still_same` and against the validated inode). Writing: `O_PATH\|O_NOFOLLOW` open of the name (opens nothing), `fstat` must be a regular file with the validated dev+inode, then reopen through `/proc/self/fd/N` for writing and `fstat` again. A swapped symlink or a non-regular object (mocked block device) is refused before anything is opened for writing. The first step still resolves the name, so a swap before it is not closed. Hard dependency: `imgguard.py` (W04), not in this branch's base; tests fetch it from agent/L09-W04-T038 when the repo has no copy. `check()` and the command line are read-only and need no marker; there is no write path in them | host-tested: tests/installer/unit/test_rootfs_placeholder_w03.py (16 tests, with `os.open` spied: a swapped symlink and a mocked S_IFBLK open nothing for writing; the only write open is `/proc/self/fd/*`; an unmarked or wrongly marked image with a valid GPT is refused byte-identical; an inode swap and a wrong ident write nothing). Not tested: a real concurrent race. |
Consequence: the image pipeline is only safe against a name swap if nobody else can write to the image's directory while it runs. That is an ASSUMPTION about the caller (images belong in a private scratch directory); I did not verify that mkimage creates or enforces one. The checks above are defence in depth, not a proof.

## 10. Open items and honest limits (read this before relying on stage 1)

- **What stage 1 is:** a bootable INSTALLED IMAGE written into a disk image file, not an installer. The QEMU tests prove that an image produced by `mkimage` plus `espdeploy` boots the test kernel under UEFI and BIOS (exit 33) and that corrupted images do not. The guest does not read the disk yet (no virtio-blk driver in the kernel), and nothing here partitions or writes a real disk.
- **Limine pin is an OPEN item for JJ.** The Limine files come from the host package (`/usr/share/limine`, Limine 12.9.4 on this machine). A pinned upstream release tarball with a verified sha256 has NOT been chosen or fetched. Until then image bytes depend on the host's limine, and `verifyimage` (which builds its BIOS reference by running the host `limine bios-install`) fails safe when the host limine differs.
- **Not verified:** real hardware, Secure Boot, 4Kn sectors, a guest that reads or mounts the rootfs partition, other firmware than OVMF and SeaBIOS.
- **Path races:** the sgdisk step runs on the opened file; mtools and limine run on `/proc/self/fd/N` paths checked before each call. The window against a hostile process racing on the path is narrowed, not closed (see section 9).
