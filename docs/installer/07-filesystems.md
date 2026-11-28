<!-- SPDX-License-Identifier: MIT -->
# 07 Filesystems: creation, formatting and mount policy

Status: DESIGN DRAFT (L09-W07, task T015). Nothing here has been run against any disk.
Evidence level: design only. No code, no test results are claimed.
Invariants are cited as INV-nn (W01, docs/installer/00-overview.md, commit 1a9facb3). FS-n are local labels that map to INV-nn; mapping below. This doc owns INV-32 and INV-33.

## 1. Scope
How the installer creates filesystems, when it may format, and how it mounts. Partition layout is
the plan (05-plan-dryrun). Authorization is 04. Byte-level write enforcement is 08. This document
adds the filesystem layer on top of those and never bypasses them.

## 2. Core rule: only plan-created partitions are formattable
A partition is formattable if and only if ALL hold:
1. The plan contains a `create_partition` operation that produces it in this run (it did not exist
   in the "before" snapshot at that start/size/GUID).
2. That operation was covered by a valid authorization (04) for this exact device id + serial.
3. The partition's identity (device serial, partition GUID, start LBA, length) still matches the
   plan at format time (re-read, not cached).
4. The plan hash presented at apply equals the dry-run hash (05).

Exception (INV-32, second clause): the owner may explicitly authorize reformatting of one
pre-existing partition by identity (serial + partition GUID). It is a named override (INV-13):
a separate `reformat_partition` plan op, shown in the plan and log, interactive typed confirmation with the full serial (INV-09), never unattended,
never covers a protected device (INV-03) and never covers an OS-owned or unknown partition unless
that partition is named individually. It is never implied by free space, adoption or whole-disk authorization (INV-06).
Everything else is NEVER formatted: pre-existing partitions (including "reuse" and "resize"
targets), foreign partitions, ESPs that existed before, unknown types (INV-24, INV-26), whole disks.
A resized partition keeps its contents; resizing is a separate op (03/14), not a format.
Reusing an existing partition without formatting requires an explicit `adopt` op plus its own authorization, and
adoption only mounts it or writes into a new directory tree. It never runs mkfs.
The existing ESP is mounted and added to, never formatted (06). Only a plan-created ESP may get FAT.

Local labels, mapped to W01's invariants:
- FS-1 (INV-32) mkfs only on a partition the plan created in this run, or one explicitly authorized for reformat by identity.
- FS-2 (INV-24, INV-32) Pre-existing partitions are never targets of mkfs, wipefs or discard, except a named reformat authorization.
- FS-3 (INV-06) mkfs never targets a whole disk device, only a partition node.
- FS-4 (INV-04) Identity (serial + partition GUID + start + length) is re-verified immediately before mkfs.
- FS-5 (INV-19, INV-20) Every mkfs/mount write goes through the write guard (08) with the partition's byte range.

## 3. Target resolution (no kernel-name trust)
Device names (nvmeXn1, sdX) change between boots. The installer resolves targets by serial and
partition GUID (by-id/by-partuuid), then checks the resulting node against the plan. If the node
disagrees with the plan (serial, size, GUID) the step aborts with no writes. Symlinks are resolved
once to a canonical node, the node is opened and fstat'ed, and the opened descriptor is what gets
used (no path reuse, to limit TOCTOU; see W11 tests).

## 4. Supported filesystems and roles
| Role | Default | Allowed | Notes |
|---|---|---|---|
| ESP | FAT32 | FAT32 only | 512 MiB suggested; 100 MiB minimum. 4Kn disks need FAT32 with matching sector size (14). |
| /boot (optional) | none (on root) | ext4, FAT32 | Only if root is encrypted/LVM and the loader needs it (06). |
| / (root) | ext4 | ext4 (first release); others after T009 | Matches T009 VFS targets (tmpfs, FAT32, ISO 9660, ext4). Others are listed only when the kernel has a driver. |
| /home (optional) | same as root | ext4 | Separate partition only on request. |
| swap | swap partition or file | swap | Optional. Not formatted if hibernation is unsupported and the user declines. |
Unsupported types are not offered. Offering an FS the kernel cannot mount is a bug.
Filesystem options are listed in the plan, not chosen inside mkfs wrappers, so they appear in the
dry-run diff. Defaults are shown; the owner may override any of them (PHILOSOPHY: owner can change
secure defaults, never silently: overrides are printed in the plan and the log).

## 5. Formatting procedure (per partition)
1. Preconditions: plan hash matches, authorization valid, identity re-verified (section 2).
2. Refuse if the partition is mounted, in swap, or opened by another process.
3. Write guard (08, W08 API): one guard per image/device. `wg_open(path, audit_fd, &err)`, then
   `wg_allow(g, start, len, label)` once per plan-created (or reformat-authorized) partition, then
   `wg_seal(g)`. After seal no range can be added and overlapping ranges are refused. All writes
   go through `wg_pwrite` / `wg_zero`. The guard enforces byte ranges only; that the range belongs
   to a formattable partition (section 2, INV-32) is decided here and by the plan, before `wg_allow`.
   Open problem: stock mkfs tools open the device and write directly, bypassing the guard. Proposed
   design: build the filesystem into a scratch image sized to the partition (scratch dir only),
   verify it, then copy it in with `wg_pwrite`. Direct mkfs on the target is NOT allowed (INV-19).
   Agreed with W08: the guard offers `wg_copy_from_file(g, scratch_path, dst_off, len)`, which checks
   the whole destination range against the allow-list, then copies in chunks through the audited
   write path (W08 reports it as added on agent/L09-W08; W07 has not built or run it). The guard's
   fd is never handed to external tools. See 08, section "Running mkfs and other tools".
   Cost: extra space and time for large partitions (scratch dir cap applies, so very large
   partitions may need a size limit in tests); open for L09.
4. Run mkfs with explicit label and UUID from the plan. No interactive prompts and no `-f`
   style force flags unless the plan states them. Tools that auto-overwrite signatures are used
   only on the allowed range.
5. Verify: re-read superblock, check type, label, UUID and size equal the plan. Run the
   filesystem checker read-only where one exists.
6. Log an audit record (JSONL): op id, device serial, partition GUID, range, fs type, options, result.
   Failure aborts the remaining destructive steps. It never retries against a different target.

Signature handling: stale signatures inside a newly created partition may be cleared, but only
within the new partition's range. Never wipe at disk level (no `wipefs` on the parent device).
Discard/TRIM of a new partition is optional, also range-limited.

## 6. Mount policy
- Target tree is mounted under a private mount point (e.g. `/target` of the installer environment),
  never over the live system's paths.
- Mount order: root, /boot, ESP (`/boot/efi` or equivalent), then others. Unmount in reverse.
- Foreign filesystems are not auto-mounted. Detection (03) reads superblocks only. Where the
  owner asks to browse a foreign FS, it is mounted read-only with `nosuid,nodev,noexec`.
- Existing ESP: mounted read-write only if the plan has a bootloader op for it (06) and the
  authorization covers it. Writes are limited to our own directory and our own boot entry.
- Mount options in the installed system come from the plan: `relatime`, `nodev,nosuid` where
  suitable, ESP `umask=0077`. Entries in fstab use UUIDs, never device names.
- After install: sync, unmount all, verify nothing is mounted from the target disks.
- Dry-run mounts nothing and runs no mkfs. It only prints what it would do.

FS-6 (INV-33) Foreign filesystems are mounted read-only and noexec, or not at all. Only new Axiovarn filesystems are mounted read-write.
FS-7 (INV-14) In dry-run mode no mkfs, mount, wipe or discard call is made (test with a call-recording stub).
FS-8 (INV-55) fstab uses UUIDs.

## 7. Failure and recovery hooks (see 12)
- A mkfs failure leaves a created but unformatted partition. The installer reports it and does
  not touch other partitions. Rollback of the partition table goes through the 12 backup.
- Power loss during mkfs: the partition is created by us, so its contents are ours to discard. On
  restart the installer compares against the saved plan and journal and offers a resume or undo.
- fsck results are recorded. A failed verify is a failed install step, not a warning.

## 8. Testable properties (host-only, FAKE disks)
Using the fake disk images from W02 and the write guard from W08. Never open a real block device.
- TST-FS-1 Plan with 1 new partition + pre-existing foreign partitions: mkfs is called exactly once,
  on the new partition; the byte-diff of all other regions is empty.
- TST-FS-2 Plan that names a pre-existing partition for mkfs WITHOUT a reformat authorization is rejected at validation. TST-FS-2b: the same plan WITHOUT the override must be refused with zero writes (the prototype can assert this today). The with-override case (allowed, only that partition changes, never unattended, never on a protected device) is design only until the override path exists.
- TST-FS-3 Target is the whole-disk node: rejected. (Per W11 covered by TestWholeDiskAndRanges; not verified by W07.)
- TST-FS-4 (owner: W11, confirmed; per W11 TestToctou on agent/L09-W11 commit 3f565407, audit-record assertion pending W08's log format; not verified by W07) Partition GUID or serial differs at format time (swapped image): abort with zero writes.
- TST-FS-5 Dry-run: call-recording stub sees zero mkfs/mount/wipe calls and the image is unchanged (hash).
- TST-FS-6 Stale plan hash: rejected.
- TST-FS-7 Mounted partition: format refused.
- TST-FS-8 Write guard denies a write just outside the allowed range (off-by-one at start and end). Implemented by W08 as a guard unit test (tests/installer/wguard/test_wguard.c on agent/L09-W08); owner confirmed by W08, requirement stays here.
- TST-FS-9 Foreign FS mount request produces ro,noexec,nosuid,nodev.
- TST-FS-10 Existing ESP: only our files change; other directories' hashes unchanged.
All of these are host tests. Mkfs against loop-less image files uses tools that operate on files
(for example mke2fs and mkfs.fat on a file at an offset). QEMU runs by W09 come later and are
labelled separately.

## 9. Open questions for L09
0. (Resolved) INV-32 now describes the reformat_partition op; W04 still owns the token format.
1. Which mkfs implementations are used (host tools vs. our own), and their licenses?
2. Does the first release support encryption on root (14), which changes /boot needs?
3. Is swap in scope for 0.0.x?
4. Native Axiovarn filesystem: none planned. Revisit if one is added.

## 10. Known gaps
- Prototype status: plan.py (W05) refuses reformat of pre-existing partitions and does not model the override; override path is design only; TST-FS-2b should assert refusal WITHOUT the override.
- All TST-FS cases are requirements; nothing in this doc has been run.
