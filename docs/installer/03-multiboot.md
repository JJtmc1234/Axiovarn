<!-- SPDX-License-Identifier: MIT -->
# 03 Multiboot safety: detection, never-touch list, resize policy

Owner: L09-W03. Task: T015. Status: design draft, no code. Nothing here was run against a disk; every claim about
installer behavior is a requirement to be tested (evidence level: design). Invariant IDs INV-nn are owned by W01;
this document uses provisional tags `MB-nn` and lists them in section 9 so W01 and W15 can map them to INV/TST ids.

## 1. Goal

A machine may hold other operating systems (the CEO's does). The installer must never damage them. The rules are:

1. Default deny. The installer may only write to byte ranges that its own plan declares AND the user authorized.
2. Foreign data is untouchable unless the user explicitly selects it by serial and types the confirmation (doc 04).
3. Detection only ever reads, and only from devices the user/plan selected for inspection (see 2.3).

## 2. Device identity

### 2.1 Never use kernel names
`/dev/nvme0n1`, `/dev/sda` etc. are unstable across boots (NVMe names swap between boots on real machines). The installer
identifies a disk by an identity tuple:

- primary: serial number (NVMe `serial`, SCSI VPD 0x80, ATA serial);
- secondary: `/dev/disk/by-id/*` link, WWN/EUI/NGUID, model, size in bytes, GPT disk GUID (if any).

The plan stores the tuple, never a kernel name. A kernel name may be shown in the UI as a convenience, labeled
"current name, may change".

### 2.2 Resolution and re-check (TOCTOU)
- Resolve tuple -> device node at plan time, display the result, and re-resolve immediately before every write phase.
  If the serial at the node differs, or more than one device matches, or none matches: abort, write nothing (MB-02).
- Open by the resolved node, then verify serial/size/GPT GUID on the open file descriptor before the first write
  (avoids swap between resolve and open). Never follow user-supplied paths that are symlinks to a different device
  without re-resolving the final target.
- Two devices with the same serial (clones, broken firmware) = ambiguous = refuse.

### 2.3 Inspection scope
Detection runs in two levels:
- Level 0 (enumeration): list devices with identity tuple, size, removable flag, transport. Reads sysfs only; no
  block device is opened. Enough to show a picker.
- Level 1 (inspection): read-only open of the selected target(s) AND, by default, all other disks (L09 decision, INV-48),
  because the installer must know another OS exists in order to protect it. Metadata only: partition tables (first and last
  LBAs), partition type GUIDs, ESP directory listing, filesystem signatures. An opt-out flag disables scanning of non-target
  disks. Opens are `O_RDONLY` only, never a writable handle; `O_EXCL` is not used (it would block mounted systems).
  Nothing is mounted.
- Opening an image (T038 hardening): `detect.ReadOnlyImage` refuses by `lstat` first, then opens the name `O_PATH|O_NOFOLLOW` (opens nothing), requires a regular file with the same dev+inode, and only then reopens `O_RDONLY` through `/proc/self/fd/N`. A device, FIFO or swapped-in symlink is never opened non-O_PATH (host-tested with `os.open` spied and `fstat` faked as a block device). This narrows the name-swap window, it does not close it. `.fd` and `.proc_path` expose the pinned descriptor to callers.
- Read-only means the I/O layer used by detection has no write method at all
  (MB-01), so detection code cannot write even by bug. Detection never mounts filesystems, never runs fsck, never
  replays journals (replay writes), never calls `blkdiscard`/`TRIM`/`BLKZEROOUT`.
- Tests and prototype code use fake disk images only (brief rule). Real devices are not opened by anything in the repo's tests.

## 3. What is detected

### 3.1 Partition tables
- GPT: protective MBR, primary header (LBA1), backup header (last LBA), entry arrays, CRC checks. Report both copies
  and whether they agree. If CRC fails or headers disagree: classify the disk `DAMAGED_TABLE`, offer no automatic
  repair, treat the whole disk as foreign-unwritable (MB-05). Never "fix" a table implicitly.
- MBR: 4 primary + extended chain with loop detection (cap depth, detect cycles). Hybrid MBR (GPT + populated MBR
  entries): treat as foreign/special, refuse to edit.
- Sector size 512 and 4096 (also 512e); all arithmetic in bytes derived from the logical sector size reported by the
  device and cross-checked against GPT header position.
- No table but data present (raw filesystem on whole disk, LUKS, LVM PV, RAID member, ZFS/ bcachefs labels, BitLocker):
  class `WHOLE_DISK_CONTENT`; never treated as "empty".
- Truly empty = first 1 MiB and last 1 MiB all zero AND no signatures found by the probe. Anything else is not empty.

### 3.2 Partition classification
Each partition gets a class from type GUID/MBR type plus content signature. Type and signature are combined;
a mismatch (type says ESP, content says NTFS) is classified `UNKNOWN` (safest).

| Class | Signals | Default policy |
|---|---|---|
| `ESP` | type C12A7328-F81F-11D2-BA4B-00A0C93EC93B, FAT32 | shared; add-only (see 6) |
| `WINDOWS_SYSTEM` | NTFS + `\Windows\System32` unreadable without mount, so use: NTFS signature + type EBD0A0A2 + sibling MSR/ESP/Recovery pattern | never touch; resize deferred (5) |
| `WINDOWS_MSR` / `WINDOWS_RECOVERY` | type E3C9E316 / DE94BBA4 | never touch |
| `LINUX_FS` | ext2/3/4, btrfs, xfs, f2fs, zfs, bcachefs signatures | never touch; ext4/btrfs may be shrink candidates |
| `LINUX_SWAP` | swap signature | foreign; never reused silently |
| `LINUX_BOOT/XBOOTLDR` | type BC13C2FF | foreign |
| `LUKS` / `LVM_PV` / `RAID_MEMBER` | signatures | never touch, never resize (MB-09) |
| `BITLOCKER` | `-FVE-FS-` | never touch; no resize |
| `APPLE_*` | HFS+/APFS types | never touch |
| `BSD_*` | FreeBSD/OpenBSD type GUIDs | never touch |
| `VENDOR_RESTORE` | OEM recovery/hidden types | never touch |
| `UNKNOWN` | no match / conflicting | never touch |
| `FREE` | unallocated gap between partitions | usable if plan covers it |
| `AXIOVARN_OWN` | Axiovarn partition type GUIDs plus label from a prior install | only touched on reinstall with authorization |

Windows detection never needs to mount NTFS; signature and layout are sufficient. OS name hints (for display only)
may come from reading files only on a read-only mount-free parser; if a parser is not available, show "unknown NTFS".

### 3.3 Existing OS inventory
Also gathered read-only, for display and for bootloader entries (doc 06):
- ESPs: `\EFI\Microsoft\Boot\bootmgfw.efi`, `\EFI\ubuntu`, `\EFI\BOOT\BOOTX64.EFI`, systemd-boot/Limine/GRUB entries,
  by reading the FAT directory read-only (own FAT reader, no mount).
- Firmware boot entries via efivars read (`Boot####`, `BootOrder`) read-only. Never write NVRAM during detection.
- BIOS: MBR boot code signatures (Windows, GRUB, Syslinux), only to label.
Result is an `ExistingSystems` report that goes into the plan as context (hash bound, doc 05).

## 4. Never-touch list

Default-deny covers this implicitly; this list is the explicit enforcement set the write guard (doc 08) must reject even
if a buggy plan asks for it. Violations abort the whole run, they are not skipped.

1. Any device not in the authorized target set (identified by serial tuple, section 2).
2. Any device flagged `protected` (by serial). A protected device is never opened for writing in any mode and no override
   covers it (INV-03, INV-13). Removing protection is a separate interactive-only "unprotect" operation (doc 04), performed
   and logged BEFORE planning, never inside an install run, never from unattended mode (MB-03). Apply fails closed when the
   protected-serials list is missing (INV-57).
3. Any partition classed other than `FREE`/`AXIOVARN_OWN`, unless the owner names it in an explicit per-partition override
   (INV-24, INV-13): listed in the plan and log, typed confirmation per item (INV-09), never on a protected device, never implied
   by a mode (guided, manual, unattended or "use entire disk" do not imply it).
4. Hard-list classes (Windows system/MSR/recovery, BitLocker/LUKS/LVM/RAID members, OEM recovery, UNKNOWN) get no default
   path to deletion or formatting. The only way is the per-partition named override of item 3, interactive (not unattended),
   and the confirmation text must name the class and say what it is. A partition on a protected disk is never overridable.
5. The partition table copies (primary, backup, protective MBR) of any device not in the target set.
6. Sectors outside the declared plan byte ranges, on any device. This includes "alignment padding", GPT header
   rewrites on non-target disks, `wipefs`/discard of the whole disk, and zeroing free space of foreign tables.
7. ESP contents other than Axiovarn's own directory and explicit add-only entries (section 6).
8. Firmware NVRAM entries not created by Axiovarn (no deletion, no reorder that drops others; reorder of BootOrder
   only prepends, with backup, per doc 06).
9. Whole-disk operations (`mklabel`, discard, secure erase, `blkdiscard`, ATA secure erase, NVMe format) on any disk not
   explicitly selected for "use entire disk" with its own typed confirmation. "Entire disk" is never the default and never
   offered for a disk that has any non-`FREE`, non-`AXIOVARN_OWN` partition unless the user ticks "erase everything on this disk".

## 5. Resize (shrink) policy

**Status (L09 decision): shrinking foreign partitions is DEFERRED. Design-only, off by default, not shipped in 0.x. 0.x supports free-space and whole-new-disk installs only. The rules below are the requirements for when it is built.** Resizers must not be vendored if GPL-2; at most invoked as separate external programs.

Shrinking foreign partitions is the riskiest operation. Policy:

1. Off by default. Guided mode offers shrink only for classes with a trusted, tested resize path (NTFS, ext4, btrfs).
   Never for BitLocker, LUKS, LVM, RAID, ZFS, XFS (cannot shrink), APFS/HFS+, unknown, or anything on a protected disk (MB-09).
2. The installer does not implement filesystem resizers itself. It calls a vetted tool (ntfsresize, resize2fs, btrfs) or
   refuses. For this to be safe the filesystem must be clean: dirty NTFS (hibernation / fast-startup / unclean flag), or
   unclean ext4 journal, means REFUSE with the instruction to boot the other OS and shut it down fully. The installer never
   clears the dirty flag or replays the journal itself (MB-10).
3. Order of operations: (a) filesystem shrink check (dry, `-n`/`--no-action`) and compute minimal size, (b) require a
   safety margin (at least 10 percent or 1 GiB free beyond minimal, whichever is larger), (c) user types confirmation naming
   the partition, serial, old size and new size, (d) back up the partition table (doc 12), (e) shrink filesystem first,
   verify, (f) only then shrink the partition boundary, never the reverse, (g) the freed range is the only new `FREE` range
   the plan may use, (h) re-read table, verify other partitions' start/size/GUID unchanged.
4. Never move a partition start (no left-shift). Shrink from the end only. Moving data is the highest-risk step and is out of scope for 0.x.
5. Never grow into another OS's reserved/unallocated space without it appearing as `FREE` in a fresh inspection.
6. Alignment: new partitions aligned to 1 MiB (and to the physical sector size if larger); gaps smaller than 1 MiB are not
   reclaimed. 4K-native and 512e handled per doc 14.
7. Resize is an operation with its own plan entry, hash-bound, with rollback instructions; if it fails midway the installer stops and
   tells the user how to restore from the table backup. It does not retry automatically.
8. Windows warning shown before any NTFS shrink: disable fast startup/hibernation, suspend BitLocker, back up. Not a gate that can
   be "accepted by default".
9. Prefer "install into existing free space" or a separate disk first in the UX ordering (doc 13).

## 6. ESP and boot sharing

- Prefer reusing an existing ESP (do not create a second one on the same disk). Reuse is add-only: create
  `\EFI\axiovarn\` and Limine files there, never modify, delete, or reformat anything else (MB-07). Formatting an
  existing ESP is forbidden in every flow except "use entire disk" on a disk whose ESP is part of the erased set.
- If the ESP is too small (Windows ESPs are often 100 MB): report; do not resize it. Fall back to a separate
  `XBOOTLDR`/boot partition of ours. Kernels and initrd never go on a foreign ESP if space is under a threshold.
- FAT writes: allocate new clusters and add a directory entry; never rewrite the FAT in-place for existing files; take a
  copy of the touched FAT/directory sectors into the backup (doc 12).
- Firmware entry: add `Axiovarn` boot entry, never delete or edit entries we did not create; BootOrder changes keep the old order after
  ours and are backed up; if NVRAM writes fail, leave things as they were and tell the user how to pick the entry in firmware.
- BIOS/MBR systems: never overwrite another OS's MBR boot code unless the user chooses to install the bootloader to that MBR; default is Limine
  in our own partition and chainloading entry added to the existing loader only if the user asks (doc 06).
- Secure Boot: do not touch keys/db. Not part of this doc.

## 7. Detection errors and uncertainty

Rule: uncertain = foreign = untouchable.
- Read error, timeout, short read: class `UNKNOWN`, abort if the plan depends on it.
- Table changed between inspection and apply (compare the table digests recorded in the plan): abort, re-inspect (MB-06).
- A device appears/disappears during the run: abort before the next write phase.
- Disk with active mounts or in use by another system (`/sys/block/*/holders`, mounts): refuse as target.
- Removable/USB target: allowed only with explicit confirmation; the installation media itself is excluded from targets.
- Virtual/loop/RAM devices: allowed only in test mode (fake disks).

## 8. Interface to other docs

- Doc 05 plan: the `ExistingSystems` report and the per-disk table digests (SHA-256 over first/last MiB and entry array) are
  inputs recorded in the plan; apply re-verifies them.
- Doc 04 authorization: per-partition and per-disk confirmations referenced in 4.3, 4.4, 5.3c.
- Doc 08 write guard: enforces sections 4 and 2.2 at the byte-range layer, independent of this logic.
- Doc 02 fake disks: needs these fixtures for tests (W02): Windows layout (ESP+MSR+NTFS+Recovery), Linux layout (ESP+ext4+swap),
  LUKS-on-partition, BitLocker marker, hybrid MBR, damaged GPT (bad CRC, header mismatch), disk with protected serial, empty disk, disk with
  raw filesystem and no table, two disks with the same serial, 4Kn disk, extended-partition loop, dirty NTFS/ext4 flags.
- Doc 06 bootloader: ESP rules in section 6.
- Doc 12 recovery: table backups and restore referenced above.

## 9. Provisional requirements and test hooks

| Tag | Requirement | Suggested test (fake disks) |
|---|---|---|
| MB-01 | Detection I/O layer has no write path | compile/API check; run detection with a write-failing fake, results unchanged |
| MB-02 | Identity re-verified before every write phase; serial mismatch/duplicate/missing aborts with zero writes | swap fake disk files between plan and apply; duplicate serial |
| MB-03 | Protected disk (by serial) can never be a write target, even with the confirmation phrase | target the protected fake disk; expect refusal and an unmodified image hash |
| MB-04 | Class mismatch or low confidence => UNKNOWN => untouchable | ESP-type with NTFS content |
| MB-05 | Damaged/ambiguous tables are never auto-repaired and never written | bad CRC, hybrid MBR |
| MB-06 | Table digest drift between inspection and apply aborts | modify image between dry-run and apply |
| MB-07 | ESP reuse is add-only; no other file/dir/FAT region changes | file-tree and sector diff of a fake ESP |
| MB-08 | Writes outside plan byte ranges rejected (with doc 08) | plan range off by one sector |
| MB-09 | No resize for BitLocker/LUKS/LVM/RAID/unknown/protected | each fixture, expect refusal |
| MB-10 | Dirty/hibernated filesystem => no shrink, no flag clearing | dirty fixtures |
| MB-11 | Shrink never moves a partition start; other partitions byte-identical afterwards | before/after table and data hashes |
| MB-12 | Unattended mode cannot touch the hard list; overrides are per partition, interactive, never on protected disks | unattended plan naming a Windows partition; override on a protected fake disk |
| MB-13 | Non-target disks are only ever opened O_RDONLY, metadata reads only, and not at all with the opt-out flag | fake whose open() records flags and ranges |
| MB-14 | Whole-disk ops (discard/wipe/mklabel) only on explicitly erased disks | audit log scan |

Evidence level for all rows: design only. Each becomes "host-tested" when W10/W11 land tests.

## 10. Open questions (RESOLVED by L09)

1. RESOLVED: scanning non-target disks is default ON, strictly read-only and metadata only, with an opt-out flag (INV-48, added by W01).
2. RESOLVED: foreign/NTFS shrink is deferred: design-only, off by default, not shipped in 0.x.
3. RESOLVED: do not vendor GPL-2 resize tools; at most call them as separate external programs. L09 relays the licensing check to Archie.

## 11. Mapping to W01 invariants (INV ids from agent/L09-W01 commit 1a9facb3)

MB-nn stays as the local tag; INV-nn is authoritative. Mine are INV-24..28.

| MB | INV | Note |
|---|---|---|
| MB-01, MB-13 | INV-28, INV-23, INV-03, INV-48 | read-only detection of all disks by default, opt-out flag |
| MB-02 | INV-02, INV-04, INV-05 | |
| MB-03 | INV-03, INV-13 | |
| MB-04 | INV-26 | |
| MB-05 | INV-27 | |
| MB-06 | INV-11, INV-18 | |
| MB-07 | INV-29, INV-30 | |
| MB-08 | INV-16, INV-20 | |
| MB-09, MB-10, MB-11 | INV-25 | |
| MB-12 | INV-10, INV-24 | |
| MB-14 | INV-06, INV-07 | |
| (class table, hard list) | INV-24, INV-13 | overrides per item only |
| (protected list missing) | INV-57 | apply fails closed; detection returns protected=False only if the list is supplied; add a test when apply exists |

Notes for W01: (a) INV-48 now covers default read-only scan of non-target disks; INV-28 wording is consistent. (b) INV-33 allows read-only mounts of foreign filesystems; this doc forbids mounting during detection (own parsers), stricter and compatible. (c) INV-25: foreign shrink deferred, design-only (resolved).

## 12. Detection output fields (detect.py)
Per partition: `touchable` (always False: no default permission, INV-24/26), `override_possible` (False on a protected disk, INV-03/13),
`hard_list` (class in section 4 item 4), `shrink_eligible` (always False in 0.x). Per disk: `protected` (serial match, case and
whitespace insensitive so a formatting difference never unprotects a disk), `protected_list_supplied`, `auto_partition_allowed`
(False if protected, inconsistent/damaged table, or the protected list was not supplied: INV-57 fail closed).
These report eligibility only; the override itself (named, typed, per partition) belongs to plan/authorization (docs 04, 05).
