<!-- SPDX-License-Identifier: MIT -->
# 02 Fake disks (T015, owner L09-W02)

Fake disks are ordinary sparse files. No test, tool or installer prototype ever opens a real block device. Evidence level of everything here: host-tested.

## Tool
`tools/installer/mkfakedisk` (Python 3 stdlib only, MIT).

    mkfakedisk list-presets
    mkfakedisk create --preset win-linux-esp --preset protected-other-os --out DIR [--seed N]
    mkfakedisk create SPEC.json --out DIR          # SPEC is one object or a list
    mkfakedisk create ... --by-id-dir DIR/by-id    # also make fake /dev/disk/by-id symlinks
    mkfakedisk inspect DIR/NAME.img [--by-id-dir D]  # print plan "before" JSON (W05 shape, integer bytes)
    mkfakedisk verify DIR/NAME.img [--unchanged LABEL_OR_INDEX,...]   # exit 0 identical, 1 modified, 2 error

Output per disk: `NAME.img` (sparse, 8 to 2048 MiB) and `NAME.json` (sidecar). Deterministic: same spec + same `--seed` gives byte-identical images and sidecars (no timestamps, GUIDs and noise come from a seeded RNG). Host-tested: 12 presets created twice one second apart, all 24 files had identical SHA-256; `--seed 7` changed the images. A different tool version may change bytes, so pin the commit if a stored hash matters.
Put output in `~/.cache/axiovarn/L09-Wxx/` (mktemp -d -p), never in the repo.

`mkfakedisk` refuses paths under /dev, /sys, /proc, symlinks and non-regular files (exit 2). Duplicate serials in one create call are refused.

## Presets
| preset | table | serial | contents |
|---|---|---|---|
| blank | GPT | FAKE-BLANK-0001 | no partitions |
| win-linux-esp | GPT | FAKE-DUALBOOT-0001 | ESP(fat32) 100M, MSR 16M, Windows(ntfs) 200M, Linux(ext4) 100M, swap 16M |
| mbr-windows | MBR | FAKE-MBR-0001 | Windows(ntfs, bootable) 128M, Linux(ext4) 64M |
| unknown-parts | GPT | FAKE-UNKNOWN-0001 | two partitions of unrecognised type GUID with random content |
| luks-root | GPT | FAKE-LUKS-0001 | ESP, Linux partition with LUKS2 magic |
| bitlocker-windows | GPT | FAKE-BITLOCKER-0001 | ESP, Windows partition with -FVE-FS- signature |
| 4kn-dual | GPT | FAKE-4KN-0001 | logical 4096, physical 4096, ESP + NTFS |
| 512e-dual | GPT | FAKE-512E-0001 | logical 512, physical 4096, ESP + ext4 |
| raid3-a/b/c | GPT | FAKE-RAID-A/B/C | disks of 128/192/256 MiB; a,b hold an md-raid signature, c an LVM2 label |
| protected-other-os | GPT | FAKE-OTHEROS-0001 | ESP, Windows(ntfs) "OtherOS", Recovery; `protected: true` |

The protected disk models JJ's other-OS NVMe. Its serial is fake and deliberately NOT the real serial. Anything that writes to a disk with `"protected": true` in the sidecar, or whose hashes change under `verify`, is a test failure (INV: foreign partitions never modified).

## Spec JSON (input)
    {"name":"x", "serial":"S1", "model":"opt", "protected":false,
     "size_mib":512, "table":"gpt"|"mbr", "logical_sector":512|4096 (alias sector_size), "physical_sector":512|4096 (>= logical),
     "gpt_sector_size":opt (write GPT structures at this size instead of the logical one, to model a mis-sized table),
     "wwn":opt, "by_id":opt, "protected_ranges":opt [[start,end),...] bytes (default whole disk if protected),
     "partitions":[{"type":"esp|windows|linux|swap|msr|recovery|unknown",
                    "size_mib":100, "start_mib":opt (default: next free, 1 MiB aligned),
                    "label":"..", "fs":"fat32|ntfs|ext4|swap|random|luks|bitlocker|lvm|mdraid|none", "bootable":opt (MBR)}]}
`name` is [A-Za-z0-9_-]. MBR allows 4 primary partitions. First usable LBA is 1 MiB.

## Sidecar JSON (output, `format: "axiovarn-fakedisk/1"`)
Keys: `format, name, image, serial, model, wwn, by_id, protected, protected_ranges, table, sector_size (= logical_sector), logical_sector, physical_sector, gpt_sector_size, size_bytes, disk_guid (GPT only), seed, disk_sha256, partitions[]`.
Each partition: `index (1-based), type, label, fs, start_lba, end_lba (inclusive), size_bytes, guid, sha256, bootable?`.
`sha256` is over the partition bytes `[start_lba*ss, (end_lba+1)*ss)`, `disk_sha256` over the whole image. Both describe the image as created, so a test can create, run the installer on a copy, then compare.
`wwn` defaults to `0x5` + 15 hex of sha256(serial); `by_id` defaults to `nvme-<model with _>_<serial>`; both are independent of the file name. With `--by-id-dir` the tool creates relative symlinks `<by_id>` and `wwn-<wwn>` to the image. mkfakedisk itself refuses symlink inputs, so installer tests resolve a by-id name by reading the symlink then passing the target; that stand-in for /dev/disk/by-id is test-only.
The serial lives only in the sidecar (a raw file has no serial). Code under test must take (image path, serial) from the sidecar and identify the device by serial, never by file or kernel name, to mirror real by-id handling.

## On-disk layout produced
- GPT: protective MBR, primary header LBA1, 128 x 128 B entries at LBA2, backup entries + backup header at the end, valid CRC32s, type GUIDs: ESP C12A7328-..., Windows basic data EBD0A0A2-..., MSR E3C9E316-..., Recovery DE94BBA4-..., Linux 0FC63DAF-..., swap 0657FD6D-..., unknown 8F1D3E2A-5B7C-4F6E-9A10-C0FFEE000001 (made up, no real OS uses it). Validated with `sgdisk -v` ("No problems found").
- MBR: real table, boot signature 55AA, type bytes 07/83/82/EF/27/DA, validated with `sfdisk -d`.
- Filesystem markers only, not real filesystems: NTFS OEM id "NTFS    " at byte 3 + 55AA; FAT32 "FAT32   " at 82 + label at 71; ext4 magic 0xEF53 at superblock offset 1024+56 + label at 1024+120; swap "SWAPSPACE2" at 4086; "random" = 64 KiB seeded noise; LUKS `LUKS\xba\xbe` + version 2 at 0; BitLocker `-FVE-FS-` at 3; LVM2 `LABELONE` at 512 and `LVM2 001` at 536; md-raid magic 0xA92B4EFC (LE) at 4096. Every partition >= 8 KiB ends with the sentinel `AXFAKE-END-MARK!` in its last 16 bytes, so a shrink or overrun that clips the tail is detected by `verify`.
These are enough for signature-based detection (W03) but are not mountable. A test needing a mountable FS must say so and run in QEMU.

## Use from Python
    import importlib.machinery, importlib.util
    l = importlib.machinery.SourceFileLoader("mkfakedisk", "tools/installer/mkfakedisk")
    s = importlib.util.spec_from_loader("mkfakedisk", l); m = importlib.util.module_from_spec(s); l.exec_module(m)
    side = m.build(m.PRESETS["win-linux-esp"], outdir, seed=0)   # returns the sidecar dict
    problems = m.verify(outdir + "/win-linux-esp.img")           # [] when unchanged

## Not done / limits
No parser is provided: mkfakedisk is a generator and a hash verifier only. A GPT/MBR reader belongs to whoever needs one (W05/W08/W10). No hybrid MBR. Footprint note: 4Kn and 512e presets validated with `sgdisk -v`; `gpt_sector_size` mismatch images are expected to trip sgdisk and are meant for detection tests. Sidecar `protected_ranges` is metadata for the guard under test; the tool does not enforce it.
