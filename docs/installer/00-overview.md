<!-- SPDX-License-Identifier: MIT -->
# Installer overview, threat model and invariants (T015)

Owner: L09-W01. Status: DRAFT v1. Other T015 docs cite invariants by ID (INV-nn).
IDs are stable. Never renumber. New invariants are appended. Retired ones are marked RETIRED, not deleted.

## 1. Goal

The Axiovarn installer must make two rules provable by test, not just promised:

1. **Multiboot safety.** Other operating systems, their partitions and their boot entries survive an install untouched.
2. **No erase without explicit authorization.** Nothing is destroyed unless the owner authorized that exact destructive operation on that exact device.

PHILOSOPHY.md applies: no mandatory account or network, no telemetry, and the owner can override secure defaults, but never silently.

## 2. Scope and vocabulary

- **Device**: a block device (disk). Identified by stable identity (serial, WWN, by-id path), never by kernel name (`nvme0n1` and `nvme1n1` can swap between boots).
- **Target device**: a device the owner explicitly selected for the install.
- **Protected device**: a device that holds another OS, or that the owner marked never-touch. A protected device is never a valid target in any mode.
- **Plan**: the complete, serialized list of operations the installer will perform (partition create/delete/resize, format, bootloader and boot-entry changes). See 05-plan-dryrun.md.
- **Byte range**: `(device identity, offset, length)` the plan may write.
- **Authorization**: an owner confirmation bound to one plan hash and the named device identities. See 04-authorization.md.
- **Dry run**: full plan computation and report with zero writes of any kind.
- **Write guard**: the single choke point all device writes go through. See 08-write-guard.md.
- **Foreign partition**: any partition not created by this install run.

## 3. Assets

| ID | Asset | Why it matters |
|---|---|---|
| A1 | Contents of every foreign partition and every protected device | Owner's other OS and data. Loss is irreversible. |
| A2 | Partition tables (GPT primary and backup, MBR) of all devices | Corruption makes other OSes unbootable. |
| A3 | ESP contents and firmware boot entries (NVRAM) belonging to other OSes | Deleting them breaks other OSes' boot. |
| A4 | Owner's intent (what they authorized) | The installer must do exactly that and nothing more. |
| A5 | The new Axiovarn install | Must be bootable and consistent after success or cleanly rolled back. |

## 4. Threat model

The installer is trusted code. The threats are mistakes, ambiguity, stale state and hostile input, not a malicious installer.

| ID | Threat | Example |
|---|---|---|
| T-1 | Wrong device chosen | Kernel names swap between boots, so `nvme0n1` is the other OS this time. |
| T-2 | Wrong scope on the right device | Whole-disk wipe when only free space was intended. |
| T-3 | Stale or mismatched plan | Disk changed between dry run and apply. Plan edited after approval. |
| T-4 | Device swap or hot-plug mid-run (TOCTOU) | Disk removed and another inserted between check and write. |
| T-5 | Path tricks | Symlink or by-id alias pointing at a protected device. Relative paths. |
| T-6 | Implicit or ambient consent | Default-yes prompt, env var, config file or `--yes` without a target silently authorizing. |
| T-7 | Installer bug writing outside the plan | Off-by-one, wrong sector size (4K vs 512), overflow in offset math. |
| T-8 | Interruption | Power loss, crash, SIGKILL mid-write. Half-written tables. |
| T-9 | Hostile or malformed disk contents | Crafted GPT with overlapping or out-of-range entries, bogus sizes, duplicate GUIDs. |
| T-10 | Bootloader side effects | Installer overwrites another OS's ESP files, boot entries or boot order. |
| T-11 | Unattended mode misuse | Automation erases a disk because a config named the wrong one. |
| T-12 | Silent override of a safe default | A "force" option that skips protection without telling the owner. |
| T-13 | Test harness hitting real hardware | A test or tool opens a real `/dev/nvme*` on the dev host. |

Out of scope for v1: malicious firmware, physical attacker with the machine, compromised installer media (covered by package/ISO verification elsewhere), and secure erase guarantees on flash media.

## 5. Invariants

Every invariant is testable. "Evidence" is the minimum evidence level that can honestly claim it: **H** = host-tested against fake disks, **Q** = run in QEMU with log, **R** = verified on real hardware (not claimed until done). W15 builds the matrix in 99-traceability.md.

### 5.1 Device identity and targeting

- **INV-01** The installer writes only to devices in the authorized target set. Any write to another device is refused by the write guard and aborts the run. (T-1, T-7) Test: plan with two devices, authorize one, force a write to the other, expect refusal and zero changed bytes on it. H
- **INV-02** Devices are identified by serial/WWN/by-id, never by kernel name. Every confirmation, plan, log and error shows identity plus size and model. (T-1) Test: swap fake disk names between runs, authorization for the old name does not match. H
- **INV-03** A protected device is never opened for writing in any mode (dry run, guided, manual, unattended, "force"). It is only ever opened read-only, and only when needed to detect OSes. (A1, T-1) Test: mark a fake disk protected, attempt every mode, expect zero writes and no write-mode open. H
- **INV-04** The target device identity is re-verified immediately before the first write and again before every destructive step. A mismatch aborts. (T-4) Test: fake disk replaced between verify and write. H
- **INV-05** Device paths are canonicalized (symlinks, by-id aliases, `..`) and resolved to identity before any decision. A path that resolves to a protected or unauthorized device is refused. (T-5) Test: symlink to protected disk. H
- **INV-06** Whole-disk targets are distinct from partition or free-space targets. Authorizing free space on a disk never authorizes the whole disk. (T-2) H

### 5.2 Authorization

- **INV-07** No destructive operation runs without an authorization that names the device identity, the exact operation class, and the plan hash. (A4, T-6) Test: destructive plan with no authorization, expect refusal, zero writes. H
- **INV-08** There is no default-yes. An empty answer, EOF, closed stdin or timeout means "no". (T-6) H
- **INV-09** Interactive confirmation of a destructive operation requires typing the full device serial and the by-id identity (no abbreviated or last-N match) and a per-operation confirmation. A bare "y" is not enough. (T-1, T-6) H
- **INV-10** Non-interactive/unattended destruction requires an explicit flag plus the exact device identity (and plan hash). A flag without a target, or a target without the flag, does nothing destructive. Environment variables and config files cannot authorize destruction alone. (T-6, T-11) H
- **INV-11** An authorization is bound to one plan hash. Any change to the plan or the observed disk state invalidates it. The observed disk state is part of the plan hash, or is rechecked at write time (INV-18). (T-3) Test: change one byte of the plan after approval. H
- **INV-12** Authorizations are single use and expire. They are never persisted across runs or reused for another device. (T-6) H RESOLVED by L09: interactive maximum 10 minutes (W04 default and maximum are both 600 s), held in memory only, unattended tokens expire with the run.
- **INV-13** Owner overrides of protections exist but are explicit, per item (per partition or per operation, never blanket), named, shown in the plan and the log, and require the same typed confirmation (INV-09). An override is never implied by a mode (guided, manual, unattended, force), never covers a protected device (INV-03), and nothing is overridden silently. (T-12, PHILOSOPHY) H

### 5.3 Plan, dry run and apply

- **INV-14** Dry run performs zero writes to any device, ESP, NVRAM or persistent installer state, and emits the same plan that apply would execute. (T-3) Test: checksum all fake disks before and after dry run. H
- **INV-15** Apply executes exactly the plan whose hash was approved: no extra operations, none omitted. (T-3, T-7) H
- **INV-16** The plan lists every write as a byte range per device identity. The guard's allow-list is derived from the plan, not computed separately. (T-7) H
- **INV-17** The plan hash is computed over a canonical serialization (stable key order, fixed number formats) and includes device identities and the observed before-state, either the full partition list or a digest of it (W05 hashes the full list, which is stricter and accepted). (T-3) H
- **INV-18** If the observed before-state differs from the plan's before-state at apply time, apply aborts before any write and asks for a new plan. (T-3, T-4) H

### 5.4 Write guard

- **INV-19** All device writes go through the write guard. There is no code path that opens a block device for writing outside it. (T-7) Test: (a) static scan by W10, tests/installer/static/test_no_raw_open.py, over tools/installer and tests/installer for opens of /dev, by-id, /sys/block and raw block paths; (b) bypass checker by W15 (L09 ruling), which tries to write around the guard and expects refusal. Neither exists yet, so INV-19 is NOT verified until both exist and pass. H
- **INV-20** The guard is default-deny: a write is allowed only if fully contained in an allowed byte range of an authorized device. Partial overlap is a denial. (T-7) H
- **INV-21** Offset and length arithmetic is overflow-safe and sector-size aware (512, 4096, and 512e). Writes are aligned as the plan states. (T-7) Test: boundary offsets, 2^63 edges, 4Kn disk. H
- **INV-22** Every guard decision (allow and deny) is written to an append-only audit log with device identity, range and plan hash. A denial stops the install. (T-7) H
- **INV-23** Reads are not restricted by the guard but the installer never reads a protected device beyond what detection needs. (A1) H

### 5.5 Multiboot and foreign data

- **INV-24** Foreign partitions are never modified or deleted: not written, formatted, relabeled, retyped, deleted, or have their GUID changed. The only exception is an explicit, per-partition, named owner override under INV-13, never on a protected device (INV-03) and never implied by a mode. Only partitions created by this run, or overridden under INV-13/INV-32, are formatted. (A1, T-2) Test: checksum foreign partitions before and after, with and without an override; an override on a protected device is refused. H
- **INV-25** Shrinking or resizing a foreign partition is never done by default. It is a separate, explicitly authorized operation, only for filesystems with a verified, supported resizer, with a clean-shutdown check, and a backup of the table first. (A1, T-2) H Proposed for 0.x: design-only, off by default (W03 agrees, L09 to decide). Refined by INV-47. RESOLVED by L09: design-only, off by default, not in 0.x scope.
- **INV-26** Unknown or unrecognized partitions are treated as foreign and untouchable. "Unknown" never means "free". (A1, T-9) H
- **INV-27** Free space is computed from validated partition tables. Overlapping, out-of-range, duplicate-GUID or otherwise inconsistent tables cause the installer to refuse automatic partitioning of that device and report why. (T-9) H
- **INV-28** Existing OSes are detected read-only on all attached disks by default (restricted to selected disks only with an explicit opt-out flag), and shown to the owner before any plan is approved. Scanning non-target disks follows INV-48. Detection never mounts a filesystem and never replays a journal, because replay writes. It uses own parsers. (A1) H

### 5.6 Bootloader and ESP

- **INV-29** An existing ESP is reused by default. Files and directories belonging to other OSes are never deleted or overwritten. Axiovarn writes only under its own directory (for example `EFI/axiovarn/`). (A3, T-10) H
- **INV-30** Firmware boot entries of other OSes are preserved. Axiovarn adds its own entry and does not remove or reorder others unless the owner explicitly authorizes a boot-order change, shown in the plan. (A3, T-10) H against a fake NVRAM, Q for real OVMF RESOLVED by L09: boot-order changes (including BootNext) always prompt, in every mode, never silent. No fallback write to EFI/BOOT by default.
- **INV-31** Bootloader installation to a disk's MBR or ESP follows the same authorization and guard rules as any other write. (T-10) H For BIOS: sector 0 (MBR boot code) is backed up first, and no forced-install option of the bootloader tool is exposed. (W06)

### 5.7 Filesystems

- **INV-32** A filesystem is created only on a partition that the plan creates in this run, or on one the owner explicitly authorized to be reformatted. That is a separate `reformat_partition` plan operation, a named override per INV-13 with typed confirmation per INV-09, never on a protected device, and never implied by free-space or whole-disk authorization. (W07) (A1) H
- **INV-33** After detection, mounting during install is read-only for foreign filesystems. Only new Axiovarn filesystems are mounted read-write. (A1) H

### 5.8 Failure and recovery

- **INV-34** Before any partition-table change, the installer saves a verified backup of the affected tables (primary and backup GPT, or MBR) outside the target disk set, and tells the owner where it is. (A2, T-8) H
- **INV-35** After interruption at any step, every foreign partition is unchanged and the table is either the original or the fully planned one, or is restorable from the backup by a documented command. (A1, A2, T-8) Test: fault injection after each guard-allowed write. H for fault injection on fake disks, Q for the end-to-end case (host fault injection does not exercise real firmware or write ordering)
- **INV-36** On error the installer stops, reports honestly what was and was not done, and never continues with a degraded plan on its own. (T-7) H
- **INV-37** Re-running after a partial install detects the partial state and does not treat its own half-done partitions as foreign data to protect or as free space to claim without showing the owner. (A5) H

### 5.9 Privacy, offline and test safety

- **INV-38** The installer needs no network, no account and sends no telemetry. All features required for a normal install work offline. (PHILOSOPHY) H
- **INV-39** The installer log contains no secrets. It may contain device identities, because the owner needs them. Logs stay local. (PHILOSOPHY) H
- **INV-40** No test, tool or harness opens a real block device (`/dev/nvme*`, `/dev/sd*`, `/dev/vd*` and so on), even read-only. Tests use image files, loop-free file-backed fakes, or QEMU with image files. Test code refuses device paths outside the scratch directory. (T-13) Test: guard in test tooling rejects any non-regular-file path; static grep in CI. H
- **INV-41** Evidence is labeled honestly. Host-only tests are never reported as QEMU runs, and QEMU runs cite their log path. (CLAUDE.md) H

### 5.10 Advanced layouts (appended, from W14)

- **INV-42** Secrets (passphrases, keys, keyfiles) never appear in plan files, dry-run output, plan hash input, the audit log or any captured output. The plan holds encryption parameters only. (extends INV-39) Test: grep all artifacts for a known passphrase string. H
- **INV-43** Every member of a multi-device layout (RAID, LVM volume group spanning disks) is individually authorized by identity. One unauthorized member rejects the whole plan. (T-1, T-6) Test: 3-disk fake RAID plan with one member unauthorized. H
- **INV-44** Arrays, volume groups and encrypted containers found on attached disks are foreign unless created by this run. Detection is read-only: no auto-assemble, no resync, no unlock. (A1, T-9) Test: fake disk with foreign RAID superblock, checksum before and after. H
- **INV-45** Plan offsets are stored in bytes. A GPT valid only at the other logical sector size (512 vs 4096) makes the installer refuse to write that disk. Override only per INV-13. (T-7, T-9) Test: same layout on 512 and 4Kn fake disks. H
- **INV-46** The guard allow-list covers the LUKS header, LVM metadata areas and RAID superblock locations of containers created by this run, derived from the plan (INV-16), and nothing beyond. (T-7) H
- **INV-47** Resizing or shrinking requires a table backup first (INV-34), a clean-state check, and refuses encrypted, dirty or unsupported-resizer foreign filesystems. Moving a partition start is unsupported. (refines INV-25) H

### 5.11 Added after review (L09, W07, W12)

- **INV-48** Any scan of a non-target disk is `O_RDONLY`, metadata only (partition table, ESP and filesystem signatures), never mounted, and never opened with write flags. (A1, T-1) (L09) Test: instrumented fake-disk layer records open flags, assert read-only. H
- **INV-49** No write happens before every region about to be written has a backup whose hash was re-read and verified. (A1, A2, T-8) (W12) Test: corrupt the backup copy, expect the write to be refused. H
- **INV-50** The other OS's boot entry and ESP files stay unchanged and bootable until the install's commit record is durable. (A3, T-8, T-10) (W12, refines INV-30) H, Q for real OVMF
- **INV-51** Ambiguous primary/backup GPT state is resolved only through the journal plus the backup, never by heuristic repair. (A2, T-8) (W12) H
- **INV-52** Rollback and restore write only ranges recorded in the journal or the backup manifest. (T-7, T-8) (W12) H
- **INV-53** Resume after interruption is never automatic and needs the identical plan hash and device identity. (T-3, T-8) (W12) H
- **INV-54** Restoring to a disk whose serial differs from the manifest is refused. (T-1, T-8) (W12) H
- **INV-55** Installed configuration (for example fstab and boot entries) refers to filesystems by UUID or equivalent stable identity, never by kernel device name. (T-1) (W07) Test: inspect generated config on a fake install for any `/dev/<kernelname>` reference. H
- **INV-56** Immediately before every destructive write, including between steps of one operation, the guard re-verifies that the target path still resolves to the authorized device (not only that the open file descriptor does). A rename-swap or re-link of the path after authorization is detected, the write is refused and the denial is audited. (T-4, T-5; strengthens INV-04 and INV-05) (W11) Test: swap the path between two steps, expect refusal and an audit entry (W11 test_GAP_swapped_path_is_detected_and_audited). H. STATUS: addressed in W08's prototype (G8 in 08-write-guard.md): lstat of the path against the authorized dev+inode before every write, denial audited as file-swapped. LIMITS (W08): it compares dev+inode, not serial/WWN, so serial binding stays with INV-02/04; and it cannot close a check-then-write race, but the write goes to the originally opened inode, never to a replacement, so a swap in that window cannot redirect the write.
- **INV-57** The apply path fails closed when the authoritative protected-serials list is not supplied or cannot be read: apply refuses to start and performs zero writes. Dry run may only warn that the list is missing and says its protection checks are incomplete. (A1, T-1, T-6) (L09) Test: apply without the list, expect refusal and zero writes; dry run without the list, expect a warning and no writes. H STATUS (W05, host-tested only): the gate exists (check_apply refuses when protected_serials is None; the CLI `check` command exits 1 with REFUSED when the list is missing or unreadable, the hash is wrong or a serial is protected, per W05 commit 646e9414 on agent/L09-W05; an earlier W05 claim about the CLI was wrong because of an argument-count bug, now fixed; validate and dry run only warn). The real apply path is not modelled yet, so the zero-writes guarantee is only enforceable once the apply path and W08's guard call check_apply. W08 (host-tested only, agent/L09-W08): the guard refuses to arm (wg_seal fails with WG_E_NOPROTLIST) unless a protected list was loaded or set (an explicit empty list counts as supplied) and a device id was set, and fails with WG_E_PROTECTED if the device is on the list. An unsealed guard denies every write. LIMITS: the C guard cannot call check_apply and cannot tell whether the list is the authoritative one, so enforcement has two layers: (1) check_apply gates before the apply driver creates a guard, and (2) the guard's own arm check. Layer 1 depends on the apply driver. OWNER (L09 decision): W04, tools/installer/apply_driver.py (image files only), chaining authparse -> check_apply -> guard -> apply -> audit. DRIVER RULE (W08): after a failed list read the driver must never fall back to wg_set_protected(n=0) or any empty list, and a zero-byte, truncated, comment-only or missing list file is never a valid empty list. W08's guard now requires at least one serial or the explicit line "!none" (host-tested), and a failed load disarms any earlier list. EVIDENCE: component-level evidence only, end-to-end pending W04's driver until its test passes.

## 6. Mapping threats to invariants

| Threat | Invariants |
|---|---|
| T-1 wrong device | 01, 02, 03, 04, 09, 28, 43, 48, 54, 55, 57 |
| T-2 wrong scope | 06, 24, 25, 28, 32, 33, 47 |
| T-3 stale plan | 11, 14, 15, 17, 18, 53 |
| T-4 TOCTOU swap | 04, 18, 56 |
| T-5 path tricks | 05, 56 |
| T-6 implicit consent | 07, 08, 09, 10, 12, 57 |
| T-7 writes outside plan | 15, 16, 19, 20, 21, 22, 36, 45, 46, 52 |
| T-8 interruption | 34, 35, 36, 37, 49, 50, 51, 52, 53, 54 |
| T-9 hostile disk | 23, 26, 27, 44, 45 |
| T-10 bootloader side effects | 29, 30, 31, 50 |
| T-11 unattended misuse | 10 |
| T-12 silent override | 13 |
| T-13 test hits real hardware | 40 |
| Policy, not threat-driven (PHILOSOPHY) | 38, 39, 42 |
| Process rule on tests and reports | 40, 41 (traced by W15's checker script, not product tests) |

## 7. Decisions and open questions

RESOLVED by L09:
0. Non-target scan is default ON, read-only, metadata only, with an opt-out flag (INV-28, INV-48).
1. INV-12 expiry: 10 minutes maximum interactive, unattended token expires with the run.
2. INV-25: foreign resize is design-only, off by default, not in 0.x scope.
3. INV-30: boot-order changes always prompt, in every mode, never silent.
4. No invariant is claimed at evidence level R. Nothing real-hardware is verified until JJ authorizes it.
5. Non-target disk scans: read-only and metadata only, now INV-48 (INV-42 was already taken by W14's secrets rule, so L09's request is numbered INV-48).

## 8. Known gaps (at integration)

- Every invariant is design only. No invariant has been verified by W01. Evidence for each comes from the owners, W15's matrix is the authoritative record, and nothing is claimed at R (real hardware) or Q (QEMU) here.
- INV-19: neither the static scan (W10) nor the bypass checker (W15) is confirmed to exist and pass.
- INV-57: component-level evidence only, end-to-end pending W04's apply driver test.
- INV-56: limited to dev+inode comparison, the check-then-write race is not closed (see the invariant).
- INV-13/24: earlier evidence was marked STALE by W15 until W03 and W04 retest against the per-partition override wording.
- INV-25/47: foreign resize is design-only and off by default, not in 0.x.
- Not modelled by W05: duplicate-GUID detection (part of INV-27) and resizer verification (part of INV-25).

## 9. Stage 1 prototype (T038): scope against the invariants

Added by L09-W13. Status as of main cc7178f8: **no stage 1 code or test exists yet** (the T038 worker branches are still at cc7178f8 or only touch review scripts). Everything below states what stage 1 is *intended* to exercise. No row here is a result. Results are recorded in 99-traceability.md section "Stage 1" only after a real run, with the command, date and log path.

Stage 1 (brief: agents/L09/T038-BRIEF.md on agent/L09-T038): `tools/installer/mkimage` writes a **disk image file** only: GPT, FAT32 ESP, Limine (UEFI and BIOS), kernel and `limine.conf` on the ESP, and a rootfs placeholder partition. QEMU then boots the image on virtio-blk (OVMF and SeaBIOS) and the guest is expected to exit 33; a corrupted ESP must not exit 33. It is not the real installer: no real device, no authorization flow, no plan or dry run, no write guard in the path unless a worker wires it in (not required by the brief).

### 9.1 Invariants stage 1 is meant to exercise

| Invariant | What stage 1 touches | Planned level |
|---|---|---|
| INV-40, INV-05 | mkimage refuses block and char devices, symlinks to them, `/dev/*`, FIFOs, directories, unmarked existing files (imgguard.py, W04/W08 tests) | host |
| INV-03, INV-01 (narrow) | By construction only image files are ever opened for writing. This is the image-file refusal rule, not the authorized-target-set check | host |
| INV-21, INV-45 | Offset and size arithmetic in mkimage (W12): byte offsets, overflow, sparse sizes | host |
| INV-32 | Only partitions created in this run are formatted (ESP, placeholder) | host (image inspection) |
| INV-31 | Bootloader install (Limine UEFI and BIOS) into the image file. Authorization and guard rules are NOT applied in stage 1, so INV-31 is not satisfied, only the file-target part is shown | host, QEMU for boot |
| INV-29 | ESP is created fresh. "Reuse an existing ESP" and "never touch other OSes' files" are NOT exercised | none |
| INV-38 | Limine files come from `/usr/share/limine`, nothing downloaded, no network or account | host (static), QEMU run only if `-nic none` is used |
| INV-39 | Log content: no home paths, real serials or devices (check-private-data.sh) | host |
| INV-41 | Honest labels: host-tested vs QEMU, SKIP is not a pass, missing tool fails loudly | process |

### 9.2 What can only be QEMU evidence

Booting the image (UEFI via OVMF, BIOS via SeaBIOS), the exit-33 result (QEMU's own raw exit status for guest value 0x10, per scripts/run-qemu.sh; the runner must require exactly 33, since 1 means the guest wrote 0 and 0 means QEMU stopped another way), and the negative control (corrupted ESP does not exit 33). These are labelled QEMU only when a log exists at a stated path. Anything the host tests assert about the image layout stays "host-tested". The kernel side that produces exit 33 depends on W11's recipe; if it is not available, the QEMU rows stay unrun.

### 9.3 What remains design-only after stage 1

Authorization (INV-07..13), plan, hash and dry run (INV-14..18), write guard in the real path (INV-19, 20, 22, 56), multiboot detection and ESP reuse (INV-24..30), boot entries and NVRAM (INV-30, 50), recovery and journal (INV-34, 35, 49..54), advanced layouts (INV-42..47), installed config (INV-55), protected list (INV-57), and the whole UX in 13-ux.md. Stage 1 has no virtio-blk driver or rootfs reading, so the guest does not use the disk beyond its presence (brief). No real-hardware (R) evidence exists for anything.

### 9.4 Known gaps and cautions

- Stage 1 passing does not show the installer is safe, only that an image-file writer boots. Do not cite a stage 1 pass as evidence for INV-01, 03, 07 or 19 beyond the narrow file-target rule above.
- mkimage's refusal list is a pattern and file-type check; it does not implement the identity-by-serial logic of INV-02, which concerns real devices.
- No new invariant numbers were added for stage 1. If the lead wants image-file-only and "overwrite only marked or empty files" as invariants, W01 should append them.
