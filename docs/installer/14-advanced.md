<!-- SPDX-License-Identifier: MIT -->
# 14 Advanced layouts (design only)

Owner: L09-W14. Status: DESIGN. Nothing here is implemented or tested yet.
Evidence level of every claim below: "design, not run". Facts about on-disk formats are
from public specs and must be re-verified against the real tools when prototypes exist.

All layouts must satisfy the shared rules in `agents/L09/T015-BRIEF.md`: the installer only
writes inside byte ranges of an authorized plan, never touches foreign partitions, never
identifies a device by kernel name (serial / by-id only), and every test uses FAKE disks.
Invariant IDs refer to W01's draft v1 (`INV-01..47`, branch agent/L09-W01, 00-overview.md;
not yet on main, numbering may still change). See the mapping table in section 6a.

Boot-critical assumption (docs/ARCHITECTURE.md): Limine, UEFI first, BIOS later. The ESP and
`/boot` stay unencrypted in every layout. Philosophy: encryption is opt-in, no mandatory
account, no key escrow, the owner can always change or remove it.

## 1. Alignment

- Default alignment 1 MiB (2048 sectors of 512 B). Start LBA of every created partition is a
  multiple of `max(1 MiB, physical_block, optimal_io_size, RAID stripe width, LVM PE size)`.
- Sizes are rounded UP to the alignment of the end boundary only when the plan stays inside
  the free extent; otherwise the plan is rejected, never silently shrunk onto a neighbour.
- The plan records `logical_sector`, `physical_sector`, `alignment` per disk, so dry-run output
  shows them and the plan hash covers them.
- GPT: first usable LBA and the backup header at the disk end are reserved. The last 1 MiB
  region is left unallocated when the disk size is not a multiple of the alignment.
- MBR/BIOS-boot path: allow the legacy 63-sector start only when the user explicitly asks to
  preserve an existing foreign layout; created partitions are still 1 MiB aligned.
- Test idea TST-A1 (INV-16, INV-20, INV-21, INV-27): for every generated plan on fake disks of sizes (odd sector counts,
  512e, 4Kn), assert start % alignment == 0 and no overlap with existing partitions.

## 2. 4K sectors (4Kn and 512e)

- Distinguish logical sector (addressing unit) from physical sector. Fake disks carry both
  values (needs W02 format field; request sent to W02).
- All plan offsets are stored in BYTES, and converted to LBAs at apply time with the disk's
  logical sector size. This avoids the classic 512-vs-4096 LBA mistake.
- GPT header and entry array positions depend on logical sector size (entry array starts at
  LBA 2 either way, but its byte offset differs). The guard allow-list (W08) must be built
  from byte ranges computed per sector size, and the GPT backup location must be included.
- A 4Kn disk cloned or imaged to a 512 device (or vice versa) has an invalid-looking GPT.
  The installer must detect "GPT valid only at the other sector size" and refuse to write,
  explaining why, rather than "repairing" it. Overriding needs the explicit
  authorization flow of W04.
- Filesystem block sizes: create filesystems with block size >= logical sector size.
- Test idea TST-A2 (INV-21, INV-45): same logical layout on 512-byte and 4096-byte fake disks must produce
  identical byte-ranges modulo sector size and pass the same guard tests.

## 3. Encryption

Choice (design proposal, open for Archie/JJ decision, see Open questions): LUKS2 as the
at-rest format, because it is an open, documented, widely supported on-disk format, which
matches "no unnecessary proprietary dependencies" and eases dual boot/recovery with other
systems. Axiovarn needs a kernel dm-crypt-equivalent plus cryptsetup-compatible userspace;
until that exists, the installer can only PLAN encrypted layouts and must mark them
`unsupported-in-this-build` at apply time. Never fake it.

Layouts:
- E1: ESP (unencrypted) + /boot (unencrypted, small) + one LUKS2 container holding root
  (directly, or LVM inside, see section 4).
- E2: unencrypted ESP only, with the bootloader loading the kernel and initramfs from the
  ESP. Simpler but the kernel image is exposed (integrity not secrecy). Default is E1.
- Home-only encryption is a possible later layout, not in scope now.

Rules:
- Passphrase entered by the user; no network, no account. TPM2/FIDO2 unlock is optional and
  additive; a passphrase keyslot always exists so the owner is never locked out by hardware
  change.
- Passphrase and derived keys never appear in plan files, dry-run output, logs, the audit
  log (W08) or the plan hash input. Plan stores only `encryption: {type, cipher, kdf, keyslots: n}`.
- Header backup: after creation, offer to write a header backup to a file chosen by the user
  (not on the encrypted device). Warn that losing the header or all passphrases means
  permanent data loss; this warning is shown in the typed confirmation, not hidden.
- Wipe on creation: initializing a LUKS container only writes inside the new partition's
  byte range. Optional "fill with random" is a separate listed operation (slow, reasoned about
  in time estimates), and is allowed only on partitions the plan created.
- Re-encrypting an EXISTING foreign partition in place is out of scope (data-loss risk,
  power-loss window). The installer never encrypts or decrypts a foreign partition.
- Discard/TRIM on encrypted volumes leaks usage patterns; default off, owner can enable.
- Dry-run must show "will create LUKS2 header (16 MiB default area) at bytes X..Y" so the
  guard allow-list covers header + data area explicitly.
- Test idea TST-E1 (INV-39, INV-42, INV-46): on a fake disk, plan E1; the apply simulation (guard in log-only mode)
  writes only inside the new partition; a secret passphrase string never appears in any
  captured output (grep the artifacts).

## 4. LVM and software RAID

Scope for the first releases: planning support, with apply gated by kernel/userspace support.

LVM:
- Layout: ESP + /boot + one PV partition; VG named `axiovarn` by default (rejects a name
  that collides with an existing VG on any attached disk; collision detection is read-only
  scanning of authorized/fake devices only).
- LV sizes in the plan are in extents; extent size default 4 MiB, always a multiple of
  the disk alignment. The PV data area start is aligned (metadata area padded so the first
  PE is 1 MiB aligned).
- Never extend an existing foreign VG on a disk the user did not authorize. Joining an
  existing VG (same VG name from another OS) is refused by default.
- Thin provisioning and snapshots: later, not in scope.

RAID (md-style or equivalent):
- Layouts: RAID1 for root (and a mirrored ESP is a special case: see below), RAID0/5/6/10
  deferred.
- All member devices must be explicitly authorized individually (typed id + serial each,
  W04). A RAID plan is rejected if any member was not authorized, even if "obviously" part
  of the set.
- Metadata version: use a format that places metadata where firmware/bootloader can still
  read the ESP. For a RAID1 ESP, metadata must be at the END of the partition (v1.0-style)
  so UEFI sees each member as a plain FAT. Caveat: firmware may write to one member and
  desync the mirror; document it and prefer two independent ESPs with a sync hook over a
  RAID'd ESP. Design default: independent ESPs, one per disk.
- Mismatched member sizes: usable size = smallest member; extra space left unallocated
  and shown in the dry-run.
- Degraded or foreign arrays found on attached disks are classified as foreign (never
  assembled and never modified without explicit authorization).
- Assembling an array for inspection must be read-only (`--readonly` semantics); an
  auto-assemble that can resync/write is forbidden during detection.

Stacking order (documented, validated by the plan engine): disk -> partition -> RAID ->
LUKS -> LVM -> filesystem, or disk -> partition -> LUKS -> LVM (single disk). Any other
stacking is rejected with a message, unless explicitly overridden by the owner.

Test idea TST-L1 (INV-01, INV-43, INV-44, INV-17): fake multi-disk set (3 sizes), plan RAID1+LUKS+LVM, check member
authorization enforcement, alignment, size = smallest member, plan hash stable.

## 5. Resize and shrink edge cases

DECISION (L09, 0.x): there is NO foreign resize or shrink in 0.x. INV-25 is design-only and
the plan has no resize operation. Everything below is the design for a later release
(INV-47 preconditions) and is not implemented or tested. Growing or shrinking partitions
the installer itself created in the same run is not a feature either.

Resize is the highest data-loss-risk operation; it applies only to partitions/filesystems
the owner explicitly selects and authorizes with a per-operation confirmation (W04).
Policy is shared with W03 (multiboot shrink policy); this section lists the edge cases.

General order: shrink filesystem -> shrink partition (never the other way around).
Grow order: grow partition -> grow filesystem. Byte ranges for each step are in the plan.

Edge cases the design must handle (each is a refusal unless noted):
1. Filesystem is dirty / not cleanly unmounted (NTFS hibernation or Fast Startup state,
   ext4 needs fsck, journal not replayed). Refuse; tell the owner what to do in the OTHER
   OS. The installer does not "force" a resize on a dirty foreign filesystem by default.
2. Unmovable data at the end (NTFS MFT mirror, `$BadClus`, pagefile, hibernation file): the
   minimum shrink size reported by the filesystem tool is used, with a safety margin
   (default 5 percent or 1 GiB, whichever larger). Plan shows both "theoretical" and
   "safe" minimum.
3. Bad sectors on the disk: refuse to shrink NTFS if the tool reports bad clusters.
4. Encrypted foreign partition (BitLocker, LUKS from another OS): cannot be resized
   without unlocking; refuse. Unlocking foreign encrypted volumes is out of scope.
5. Partition not the last one: shrink frees space AFTER it only; moving a partition start
   is a different, riskier operation (data move) and is NOT supported in v1.
6. Extended/logical MBR partitions: shrink inside the extended container; the container
   boundary is part of the guarded ranges.
7. Free space created in the middle of a layout may be unusable for LVM/RAID members that need
   contiguous sizes; plan engine validates before any write.
8. Alignment after shrink: new end is aligned DOWN (never up past the filesystem end).
9. Power loss mid-resize: resize steps are not atomic. Before shrink, the installer
   requires a partition-table backup (W12) and warns that a filesystem resize mid-flight
   may leave the filesystem needing repair; abort conditions are documented in 12-recovery.md.
10. LVM/RAID resize: LV shrink needs filesystem shrink first; RAID member resize is out of
    scope (refuse).
11. Disk size changed since the plan (virtual disk grown, USB swap): plan hash includes
    disk size and serial; mismatch means plan is stale, abort (cross-ref W05/W11).
12. Btrfs/XFS: XFS cannot shrink (refuse). Btrfs shrink is online-only on mounted fs;
    support deferred.

Test idea TST-R1 (INV-25, INV-34, INV-47, INV-18): fake disks with NTFS-like and ext4-like partition headers (no real
filesystem needed for plan-level tests): assert refusal for each of cases 1, 4, 5, 11 and
that a valid shrink produces ranges only inside the selected partition and the new free
extent.

## 6. Interaction with other docs

- W03 multiboot: foreign partitions and shrink policy; this doc adds the technical edge cases.
- W04 authorization: per-device and per-operation confirmation also applies to every RAID
  member, to resize and to "fill with random".
- W05 plan: needs fields: logical/physical sector, alignment, stack description (RAID, LUKS,
  LVM), extent sizes, encryption params (no secrets). Request for these fields goes to W05.
- W07 filesystems: only created partitions are formatted; LUKS/PV/RAID member creation counts as
  a created partition.
- W08 guard: allow-list must include LUKS header region, LVM metadata areas and RAID
  superblock offsets computed from the plan, in bytes, per sector size.
- W12 recovery: header backups, partition-table backup before resize.

## 6a. Invariant mapping (W01 draft v1)

| Topic | Invariants | How this doc relies on them |
|---|---|---|
| Alignment, byte-based plan | INV-16, INV-20, INV-21 | Ranges in bytes; guard allow-list derived from plan; sector-size aware arithmetic (512, 4Kn, 512e) |
| GPT valid at other sector size, inconsistent tables | INV-27, INV-13 | Refuse auto-partitioning; override only explicit and logged |
| RAID members, per-device auth | INV-01, INV-02, INV-07, INV-09 | Each member authorized individually by serial; no default-yes |
| Foreign arrays/VGs/encrypted volumes | INV-24, INV-26, INV-33 | Treated as foreign, read-only inspection only |
| LUKS/PV/RAID member creation | INV-32 | Counts as a created partition, formattable only if the plan creates it |
| Secrets not in plan/logs/hash | INV-39, INV-17 | Plan holds encryption parameters only |
| Resize | INV-25, INV-34, INV-35, INV-11, INV-18 | Separate authorized op, table backup first, stale plan aborts |
| Offline, no account | INV-38 | Local passphrase only; TPM/FIDO2 optional |
| Secrets, members, foreign containers, bytes, metadata ranges, resize | INV-42, INV-43, INV-44, INV-45, INV-46, INV-47 | Added by W01 at W14's request; each has a TST id above |
| Tests on fake disks only | INV-40, INV-41 | All TST ids here are host-only until a QEMU run exists |

## 6b. Status of requests to other workers

- W05 (plan, branch agent/L09-W05, host-tested only per W05): plan now has device
  logical_sector/physical_sector/alignment, hashed disk size and serial, create-op `stack`
  {raid|luks|lvm, members, extent_size, params} and `metadata_ranges` feeding the write
  ranges; secret-looking `stack.params` keys are refused (INV-42). NOT modelled yet:
  per-member RAID cross-checks (INV-43, smallest-member sizing) and LVM extent math. Foreign
  resize is not in the plan (design-only, INV-25). These gaps remain open for TST-L1 and TST-R1.
- W02 (fake disks, 07cf645f on agent/L09-W02, docs/installer/02-fake-disks.md): delivered.
  Per-disk logical_sector/physical_sector; presets `4kn-dual` (4096/4096), `512e-dual`
  (512/4096); spec option `gpt_sector_size` writes the GPT at the other sector size (for
  TST-A2 / INV-45); `raid3-a/b/c` (3 disks 128/192/256 MiB, md-raid magic on a,b, LVM2 label
  on c) for TST-L1; `luks-root` preset and fs markers luks|bitlocker|lvm|mdraid for INV-44 and
  TST-R1 case 4. Signatures are magic bytes only, so tests check detection and refusal, not
  real unlocking or assembly. Generator: `mkfakedisk create SPEC.json --out DIR`.

## 7. Resolved decisions and known gaps

RESOLVED (by L09 decisions, plan/guard integration):
- Foreign resize: not in 0.x, INV-25 design-only (section 5), plan has no resize op.
- Protected devices: the protected-serials list fails closed; `device.protected` in the plan
  is advisory only and never the sole protection (INV-03, INV-26). RAID/LVM member and
  array detection (INV-43, INV-44) must follow the same fail-closed rule: unknown means
  foreign and untouched.
- Write ranges: the guard allow-list is the plan's `write_ranges`, coalesced only for
  overlapping or identical ranges, never merged across gaps. LUKS header, LVM metadata and
  RAID superblock ranges (INV-46) stay separate exact ranges.
- Confirmation: the full serial is typed, for every RAID/LVM member too (INV-09, INV-43).

KNOWN GAPS (open, not blocking the design):
1. LUKS2 as the encrypted-volume format is a proposal; JJ/Atlas have not confirmed.
2. Kernel dm-crypt, RAID and LVM equivalents do not exist. Apply of encrypted/RAID/LVM
   layouts is gated as `unsupported-in-this-build` until they do. Plan-only is supported.
3. Multi-disk ESP default (independent ESPs, proposed) is not confirmed.
4. Btrfs subvolumes/RAID profiles are not covered.
5. W05 does not model per-member RAID cross-checks (smallest-member sizing) or LVM extent
   math, so TST-L1 and TST-R1 have no executable checks yet. No tests exist for any
   TST id in this doc; all are host-only ideas (INV-41).
6. 02-fake-disks signatures are magic bytes only: no real unlock, assembly or resize test.

Invariants cited: INV-01, 02, 03, 07, 09, 11, 13, 16-18, 20, 21, 24-27, 32-35, 38-47 (W01
draft; INV-42..47 added at W14's request).
