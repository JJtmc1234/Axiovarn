<!-- SPDX-License-Identifier: MIT -->
# 12 Installer failure and recovery design (T015, L09-W12)

Status: design draft. Evidence level of everything below is "design" unless a section says otherwise.
INV-nn ids are W01's (see section 9).

## 1. Goal
Whatever happens mid-install (power loss, crash, I/O error, user abort), the machine must end in one of
two states: (A) the original state, or (B) a fully installed state. A third state, "foreign data damaged",
is never acceptable. A half-installed state is acceptable only if it is detectable, leaves foreign
partitions and the other OS's boot path intact, and can be resumed or rolled back.

## 2. Principles
1. Order operations so that the destructive-to-foreign step never exists. We only write inside the
   plan's byte ranges (W08 write guard), so foreign partitions are never in the blast radius.
2. Make the partition-table change the LAST irreversible-looking step of the disk layout phase, and
   make it a single atomic-as-possible write (see 4).
3. Back up before any write; back up is verified (re-read, hash) before the first write is allowed.
4. Journal every step (intent, then completion) to a durable journal on the installer medium (never
   on a target disk until its partition exists). Resume and rollback are both driven by the journal.
5. Idempotent steps: re-running any step after a crash gives the same end state.
6. Rollback only ever writes ranges that the journal says we wrote. Rollback goes through the same
   write guard and authorization as install (no special bypass).
7. No telemetry, no network required. Backups are local files the owner can read, copy and delete.

## 3. Phases and crash behaviour
| Phase | Writes | State after power loss here | Recovery |
|---|---|---|---|
| P0 plan + dry-run | none | original | nothing |
| P1 backup | backup files on installer medium / user-chosen location | original | discard partial backup (hash file missing = incomplete) |
| P2 authorize | journal record only | original | re-authorize (tokens are not resumable across a crash unless plan hash matches, see 6) |
| P3 partition table | primary GPT/MBR region + backup GPT | old table, new table, or torn (see 4) | verify against journal; restore from backup if torn |
| P4 format new partitions | only inside created partitions | table new, new partitions unformatted/partial | re-run format (idempotent); or rollback table |
| P5 copy system | only inside created partitions | partial system | re-run copy or rollback |
| P6 bootloader + ESP | Limine files on ESP, NVRAM boot entry | ESP files possibly partial, NVRAM entry may or may not exist | see 5 |
| P7 commit | journal state=COMMITTED, fsync | installed | none |

Rule: the other OS's boot entry is never removed, reordered or overwritten before P7 is durable
(INV-50). We may ADD our entry in P6; making ours first in BootOrder is the very last step after the
commit record is durable, and is skipped if the owner declined it.

## 4. Partition table: backup, atomic update, restore
### 4.1 What a backup contains
For GPT: protective MBR (LBA 0), primary header (LBA 1), primary entry array, backup entry array,
backup header (last LBA), plus disk GUID and logical sector size. For MBR: LBA 0 (and EBR chain if
logical partitions exist). Stored as a single file: `ptbackup-<diskid>-<utc>.json` + raw `.bin`
regions, with SHA-256 of each region and the disk identity (by-id and serial, never the kernel name).
The backup is by design a few KiB to ~1 MiB.
### 4.2 Torn-write safety
GPT has two copies, which we exploit: write order is
1. write new entry array + header into the BACKUP copy (end of disk) first, fsync/flush;
2. then write the PRIMARY entry array, then primary header last (header holds the entry array CRC,
   so a valid header implies a complete array), flush;
3. update protective MBR last.
After a crash at any point at least one valid, CRC-correct table exists: before step 2 completes the
primary is still the OLD table and valid; the backup copy is NEW. Detection rule: if primary and backup
differ and both CRCs are valid, compare to the journal: journal says which table was intended.
A mismatch is resolved only by the journal + backup file, never by guessing (INV-51). Firmware/tools
that "repair" by copying primary over backup are fine for the old table but would destroy the new one,
hence the journal records the intended table hash.
MBR: single sector, written atomically in practice at 512 B on most media; not guaranteed on all. We
require the backup file and verify-after-write (read back and compare).
### 4.3 Restore
`restore` writes ONLY the byte ranges listed in the backup manifest (protective MBR, headers,
arrays) after the backup hashes verify, and after authorization of the same device identity. Refuses if
the disk's serial differs from the manifest (so swapped nvme names cannot cause a wrong-disk restore).
Restore never touches partition contents. Dry-run restore prints the ranges and a before/after diff.
### 4.4 Verify-after-write
After every table write, re-read the regions, check CRCs and compare to the planned bytes. A failure
aborts and triggers rollback (see 7).

## 5. Bootloader and ESP recovery
- ESP: before writing, snapshot the list of files we will touch (path, size, hash) and copy any
  pre-existing file we will overwrite to `esp-backup/` (we normally only add `EFI/axiovarn/` and
  `limine` files and never replace `EFI/Microsoft`, `EFI/BOOT/BOOTX64.EFI` of another OS unless the
  owner opts in, then it is backed up and recorded).
- Write new files to a temp name then rename (FAT32 rename is the best available atomicity); the
  journal records both.
- NVRAM: record BootOrder and every Boot#### entry before the change (efibootmgr -v text into the
  journal). Rollback restores the exact previous BootOrder. In tests the NVRAM is a fake model (W06).
- If a crash leaves our entry pointing at missing files, firmware falls through to the next entry
  (the other OS), which is why we never put ours first before commit.
- BIOS/MBR boot code: backup the first 440 bytes + partition table sector; restore only those.

## 6. Journal and resume
Journal format: append-only JSON Lines, one record per step: `{seq, step, state: INTENT|DONE,
ranges:[{dev_id,start,len}], plan_hash, prev_hash, hash}` (hash chain so truncation/tamper is
detected; a torn last line is ignored). Location: installer medium (RAM + file); copy kept in the
target's new root once it exists.
Resume: on restart the installer finds the journal, shows the owner a summary (what was done, what was
not) and offers: Resume, Roll back, or Abandon (leave as is, print how to restore). Never auto-resumes
and never defaults to destructive choices (consistent with W04: no default-yes). Resume requires the
same plan hash and the same device identity (by serial); otherwise only Roll back / Abandon are offered.
Roll back after P3 means: restore the partition table from the backup, which removes the new
partitions; the freed space was previously free or was shrunk-from (see 8).

## 7. Rollback rules
- Rollback target ranges = journal ranges with state DONE or INTENT only. Anything else is refused by
  the write guard (so a corrupt journal cannot widen the writes) (INV-52).
- Rollback order is the reverse of install order.
- If rollback itself is interrupted it is just another resumable operation (journal records it).
- A rollback of a partition SHRINK (see 8) is not possible by table restore alone; see 8.

Prototype status: tools/installer/ptbackup.py `restore` writes ONLY through W08's write guard
(ctypes against a shared lib built from `wguard.c`, located via `WGUARD_SRC` or tools/installer/wguard).
- Allow-list = the manifest regions; each region must also be GPT metadata by layout (fixed names,
  primary ones in the first 34 sectors, backup ones in the last 34), so a tampered manifest cannot name
  foreign ranges (INV-52, INV-24).
- A protected-serials file is mandatory (empty or missing file is an error; `!none` is explicit),
  the device id is the manifest disk id, and a device on the list is refused at seal (INV-57, INV-03).
- Authorization (INV-07/11/12, W04 `TokenRegistry`): restore takes a single-use token bound to
  (op, by_id, serial, plan hash). It is consumed after the guard is sealed and before it is armed. Missing, unknown, expired,
  reused or mismatched (other op, other plan hash) tokens refuse with zero bytes changed. `op` is
  `restore-table` (W04 authparse 98916144), bound to (op, by_id, serial, plan hash, manifest digest = sha256 of the backup
  manifest, the same value the journal START record stores). A create-table token or one for another manifest
  is refused (tests). apply_driver cannot drive restore yet (the plan engine has no restore op), so restore is called as a library API.
  Plan op: `ptbackup.plan_op(bdir, serial)` emits W05's `restore-table` shape (manifest digest, disk_id, the 5 regions with off/len/sha256);
  W05's plan.py (e623cd81) accepted it in a host check. The tool requires each region to be EXACTLY its GPT metadata zone
  (stricter than plan.py's "inside the zone"), so a shrunk or shifted region is refused at restore time.
  Restore is therefore API-only; the CLI has backup only, since a token lives only in process memory.
- Re-check before every write (INV-04): the guard's precheck hook verifies the image path still
  refers to the same file (dev+inode, regular, not swapped) and that `serial_fn()` still returns the
  authorized serial. Tests: serial changed and file replaced at write time both deny the write and leave the
  image and the replacement untouched.
- Every decision is audited by the guard (INV-22). If the guard or authparse cannot be found
  (in-repo tools/installer first, then WGUARD_SRC / AUTHPARSE_SRC), restore refuses.
- Evidence: host-tested, 14 tests pass with both present. Without them 12 SKIP and the runner exits 1
  unless `--allow-skip` (skips are not passes). Journal (section 6) is implemented for restore, host-tested: hash-chained JSONL outside the image
  (START with plan hash, serial and manifest hash; INTENT/DONE/FAILED per region; RESUME; COMMIT).
  Resume requires the same plan hash, serial and manifest (INV-53) AND a fresh token. Resume does not trust
  the journal for what is on disk: each region is compared by read-back through the guard and skipped
  only if it already matches. Tests: crash at each of the 5 region boundaries then resume (foreign bytes
  intact at every point, exactly k regions restored at crash), a torn region rewritten, other plan/serial/backup
  refused, torn last journal line dropped, tampered middle refused, journal path equal to the image refused.
  Limits: crashes are simulated at write boundaries (pre-write hook raising) and one hand-torn region;
  no sub-sector tear model, no reordering. W08's `write-result` audit records are not yet consumed.
  Not covered: 4Kn disks, journal on the target, rollback of install steps beyond table restore.

## 8. Shrinking a foreign partition (highest risk)
Resizing an existing foreign filesystem is the only case where foreign data is rewritten.
Recommendation (for W03/W14 to confirm): the installer does NOT resize foreign filesystems itself in
v1. It asks the owner to shrink from the other OS (which knows its own filesystem), then uses the
freed space. If a later version offers it, it must: require an explicit separate authorization, require
a full verified backup or an owner-signed "I have my own backup" acknowledgment, and treat a crash
during the move as "run the filesystem's own check and the filesystem tool's resume", not our rollback.
This keeps INV "foreign partitions never modified" (W01) simple and testable.

## 9. Invariants
W01's INV ids (docs/installer/00-overview.md, branch agent/L09-W01) are authoritative. This design
relies on the ones below.
| Used here | Meaning for recovery |
|---|---|
| INV-34 | verified backup outside the target disk set before any table change (section 4.1) |
| INV-35 | crash at any step: foreign intact, table original or fully planned or restorable (sections 4, 10.2) |
| INV-24 / INV-25 | foreign never modified; no resize by default (section 8) |
| INV-19 / INV-20 / INV-22 | rollback/restore go through the guard, default-deny, audited (section 7) |
| INV-02 / INV-04 | restore identity matched by serial, re-verified before writes |
| INV-11 / INV-12 | tokens bound to plan hash, not persisted: resume needs fresh authorization |
| INV-30 | other OS boot entries preserved (section 5) |
| INV-37 | re-run after partial install detects own partial state (section 6) |
| INV-40 | fault tests use image files only; ptbackup.py refuses non-regular files |
Additions adopted by W01 (final ids, section 5.11 of 00-overview.md):
- INV-49 No byte write occurs before every region to be written has a backup whose hash was re-read and verified (INV-34 is the partition-table case).
- INV-50 Other-OS boot entry and ESP files remain unchanged and bootable until the commit record is durable (refines INV-30).
- INV-51 Ambiguous table state (primary and backup disagree, both CRC-valid) is resolved only via journal plus backup, never by heuristic repair.
- INV-52 Rollback and restore write only ranges recorded in the journal or backup manifest, so a corrupt journal cannot widen writes.
- INV-53 Resume is never automatic and requires an identical plan hash and device identity.
- INV-54 Restore to a disk whose serial differs from the manifest is refused.
Evidence note: INV-35 is host fault injection (H) plus QEMU end-to-end (Q), because host fault
injection does not exercise real write ordering (section 10.4).

## 10. Fault injection design
All on FAKE disks (W02 images), never a real device. Host-tested first; QEMU later when a bootable
image exists (W09).
### 10.1 Mechanism
The write guard (W08, docs/installer/08-write-guard.md) is the single choke point for writes. The
fault layer is a test-only backend installed with `wg_set_backend(g, &wg_backend_t{pread, pwrite,
fsync, ctx})` before `wg_seal`; production code must not set a backend. `wg_sync(g)` is the flush
barrier (audited, calls backend fsync). The allow-list, audit and prechecks run BEFORE the backend, so
the fault layer only ever sees writes the guard allowed. It wraps the guard's fd (file-backed fake
disk), counts write calls and can inject:
| Fault | Behaviour |
|---|---|
| CRASH_AFTER_N | after N write ops, raise/stop; the file keeps exactly what was written (power loss at a write boundary) |
| TORN_WRITE | the Nth write persists only a prefix (sector-granular or sub-sector) of its bytes |
| REORDER | writes between flush barriers are applied in a seeded random order, unflushed ones may be dropped (models volatile cache) |
| IO_ERROR | the Nth read or write returns EIO (and optionally every later one) |
| SHORT_WRITE | returns fewer bytes than requested |
| ENOSPC | on the installer medium (journal/backup location) |
| BITROT | flip a bit in a backup/journal file to test hash detection |
| DEVICE_SWAP | identity (serial) changes between steps, expect abort |
The fault layer is compiled/enabled only in test builds; the shipping installer has no hook to
simulate faults, so it cannot be abused as a bypass.
### 10.2 Exhaustive crash-point sweep (the core test)
1. Run the install once on a fake disk with a recording layer, learn the total write count W.
2. For N in 0..W: fresh copy of the pristine image, run install with CRASH_AFTER_N, then run the
   recovery entrypoint (decide: resume / rollback) and also the "just boot" check.
3. Assert after each N: INV-35 (foreign partition hashes equal), a CRC-valid table exists, journal
   state is self-consistent, and rollback yields a disk byte-identical to the original in all regions
   we are allowed to write, and resume reaches the same final hash as an uninterrupted run
   (determinism requires a fixed disk GUID/timestamps in test mode).
4. Repeat with TORN_WRITE at each N for sector/sub-sector splits, and REORDER with several seeds.
Cost is O(W) installs of tiny images, fine on the host.
### 10.3 Test catalogue (TST ids proposed, W15 to map)
- TST-R01 crash sweep, no tear: foreign hashes intact, rollback restores original.
- TST-R02 crash sweep with torn writes.
- TST-R03 crash sweep with reordering (seeds 1..20).
- TST-R04 resume reaches same end state as an uninterrupted install.
- TST-R05 backup file corrupt (BITROT): restore refuses, no write happens.
- TST-R06 restore to wrong serial: refused (INV-54).
- TST-R07 journal truncated/torn last line: ignored; tampered middle: refused.
- TST-R08 journal claims ranges outside the plan: write guard blocks rollback (INV-52).
- TST-R09 IO_ERROR during backup: no write to target ever happens.
- TST-R10 IO_ERROR during table write: abort + rollback, verified.
- TST-R11 ESP: crash mid file copy: other OS entry and files unchanged; our partial files removed on rollback.
- TST-R12 ENOSPC on installer medium: abort before the first target write.
- TST-R13 primary/backup GPT disagree with valid CRCs: resolved via journal only (INV-51).
- TST-R14 4K logical sector fake disk variant of R01 (W14 overlap).
- TST-R15 Interrupted rollback is resumable.
### 10.4 Limits (honest)
This models write-boundary crashes and a simple volatile-cache model. It does not model real flash
firmware behaviour, lying disks that ignore flush, or partial sector tears at the physical level.
Real hardware testing is out of scope (rule: no real disks), so claims are limited to "holds on the
model". QEMU runs can exercise the sweep with `-drive file=fake.img` and a kill -9 of QEMU as the power
cut, which exercises the host page cache path as well; label those "run in QEMU, log at <path>".

Audit caveat (from W08): the guard logs a write as "allow" before the backend runs, so a torn or
lost write still appears as allowed in the audit log. Recovery therefore must not treat the audit log
as proof that bytes reached the disk; only the journal DONE record (written after a verified
read-back, section 4.4) and the post-write verification count. TST-R02/R03 assert this explicitly.

## 11. Open questions for W03/W05/W08
- W05: resolved. `write_ranges()` on agent/L09-W05 lists labelled ranges (protective MBR, GPT headers/entries both copies, created extents, metadata, ESP files only under EFI/axiovarn/); dry-run JSON has device by_id+serial, `before_digest`, and an optional hashed `deterministic` {disk_guid, timestamp} block. It does not hold pre-existing table bytes: the backup/journal here captures those, and backup regions must cover every table range the plan lists (INV-49). Rollback-only-journal-ranges (INV-52) is enforced on this side.
- W08: resolved. `wg_sync` barrier and `wg_set_backend` exist on agent/L09-W08.
- L09 decision: v1/0.x never resizes foreign filesystems (INV-25 design-only, off by default); section 8 is the future-version design.
- W04: token lifecycle across a crash: proposal is that tokens die with the process; resume
  requires fresh authorization for the same plan hash.
