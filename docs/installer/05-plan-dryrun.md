<!-- SPDX-License-Identifier: MIT -->
# 05 Plan and dry-run engine

Status: design plus host-tested prototype (`tools/installer/plan.py`). Owner: L09-W05. Evidence level: host-tested only. No device was ever opened.

## Principle
The installer first builds a **plan**: plain JSON data describing the target device, its state before, and an ordered list of operations. The dry run only reads that data and prints what would happen. Apply must run the **same bytes** the user saw. This is enforced by a plan hash.

## Plan format (`axiovarn.installer.plan/1`)
```
schema                      "axiovarn.installer.plan/1"
device.by_id                /dev/disk/by-id/... name (never nvmeXn1; kernel names swap between boots)
device.serial               serial of the target
device.size_bytes           integer (disk size and serial are inside the hash, so a grown or swapped disk makes the plan stale)
device.logical_sector       512 or 4096 (sector_size accepted as alias)
device.physical_sector      default = logical; must be a multiple of it
device.alignment            default 1 MiB; multiple of physical_sector
authorized_device_serial    serial the user typed/confirmed (see 04-authorization); must equal device.serial
before[]                    snapshot: {id, start, size, owner}  owner e.g. esp, foreign-windows, foreign-linux, unknown, axiovarn
deterministic               optional {disk_guid, timestamp}: fixed values for reproducible test runs (hashed)
operations[]                ordered: create | delete | format | wipe-table | esp-write | restore-table
approval                    optional, EXCLUDED from the hash (holds the authorization token, W04)
```
All numbers are integer bytes; floats are rejected so hashing is exact. The schema is enforced by `validate_and_apply()` in code; there is no separate JSON Schema file yet (see open items).

Operation rules (each produces an error, not a warning):
- `format` only on a partition created by the same plan (only created partitions are formattable).
- `delete` of a non-`axiovarn` partition needs `confirm_destroy_owner` equal to its owner.
- There is no `resize` op: resizing a foreign partition is design-only (INV-25), so a plan containing one is rejected as an unknown op.
- `create` may carry `stack` ({type raid|luks|lvm, members as identity strings, extent_size, params}) and `metadata_ranges` ([{start,end,why}] for LUKS header, LVM metadata, RAID superblock; must lie inside the new partition). Keys that look like secrets (pass, secret, password, keyfile, token, ...) anywhere in `stack.params` are refused: only type, cipher, kdf and keyslot counts belong in a plan.
- `esp-write` writes files only under `EFI/axiovarn/` (INV-29) on an existing ESP, each with an explicit byte range inside it.
- `wipe-table` is the only whole-disk operation. It needs `confirm_wipe_serial` equal to the device serial, is refused on a device with `device.protected: true` (INV-03), and is refused whenever the before-state contains any partition not owned by `axiovarn` (INV-06/07/24). Foreign partitions can only go through per-partition `delete` with `confirm_destroy_owner`.
- `format` of a pre-existing partition is refused with an explicit message, and there is no `reformat` op. INV-32 allows an owner-authorized reformat in principle; that is not modelled here and needs a design decision (L09/W11 TST-FS-2b).
- `device.by_id` must be `/dev/disk/by-id/<name>` with a known prefix (nvme-, ata-, scsi-, usb-, wwn-, virtio-, mmc-, FAKE-), no traversal, no kernel-name form (nvme0n1, sdb, ...), not a `-partN` entry, and must contain the serial (wwn-/nvme-eui./nvme-uuid. forms excepted, since they do not embed it). `device.protected` is an optional boolean.
- No overlaps, sector alignment, inside the usable area (primary and backup GPT excluded). Non 1 MiB alignment is a WARN.
- Device identified by serial and by-id path; a kernel name like `/dev/nvme0n1` is refused.
- Plan files under `/dev` are refused.

## Protected devices and foreign partitions
- `device.protected` in the plan is advisory only. The authoritative source is the protected list keyed by serial (W03/W04), re-read from device metadata by the caller at apply time and passed as `protected_serials` to `validate_and_apply`, `write_ranges` and `check_apply` (CLI: `--protected-serials FILE`, one serial per line). A plan with `protected:false` (or no flag) for a serial on that list is refused. Dry run and validate without a list only emit a WARN (advisory flag only). `check_apply` (the apply gate) FAILS CLOSED: it refuses when no list is supplied; an explicitly empty list is a valid answer. The CLI `check` needs `--protected-serials`.
- A protected device (by either source) allows NO operation of any kind in a plan (INV-03); an empty-operation plan (inspection only) is fine.
- Per L09's decision, deleting a foreign partition is allowed only as an explicit, per-partition, named owner override (INV-13): never implied by another op or mode, never on protected devices, and in unattended mode only with that exact override inside the authorization (W04). It is a separate per-partition `delete` op with `confirm_destroy_owner` naming that partition's owner. It is never implied by another op, and `wipe-table` cannot be used as a shortcut. Cross-check with W01's INVs: INV-24 says foreign partitions are never modified and INV-26 treats unknown as untouchable; INV-13 permits explicit, named owner overrides with typed confirmation. The plan layer only makes the override explicit and per partition. Whether INV-24 permits deletion at all even with an override is a policy question for W01/W03; the per-partition authorization itself (INV-07/09, token naming the partition) is W04's, not checked here.

## Converter from `mkfakedisk inspect`
`from_inspect(inspect_json, operations, authorized_serial)` turns W02's `{device, before}` output into a plan. It keeps device by_id, serial, size, sector fields, table and the advisory protected flag, and keeps `type`, `fs` and `guid` per partition in `before` so a swapped partition with identical geometry makes the plan stale. Examples: `tools/installer/example-inspect.json` (real output of `mkfakedisk inspect` on a generated `win-linux-esp` image, by W02's tool, no `--by-id-dir`) and `tools/installer/example-plan-from-inspect.json`. Test: `ConverterOnRealFakeImage` in `tests/installer/unit/test_plan_w05_regressions.py` generates an image in `~/.cache/axiovarn/L09-W05/` and removes it; skipped if `mkfakedisk` is not found (`MKFAKEDISK=path`). Evidence: host-tested.

## restore-table (recovery, W12)
```
{"op":"restore-table",
 "backup":{"manifest_digest":"<64 hex>","disk_id":"<device serial>","dir_label":"<display only>"},
 "regions":[{"name":"pmbr|primary_hdr|primary_array|backup_array|backup_hdr","off":N,"len":N,"sha256":"<64 hex>"}, ...]}
```
Example: `tools/installer/example-restore-plan.json`. `manifest_digest` is W12's `ptbackup.manifest_digest` (sha256 of the manifest re-dumped with sort_keys). The plan engine cannot read the manifest, so the caller copies its regions in; they are hashed (digest, disk_id, each region's off/len/sha256), `dir_label` is not. Rules: it must be the only operation; `disk_id` must equal the device serial (INV-54); all five regions are required and each must be EXACTLY its fixed GPT metadata zone for the device's logical sector size (pmbr LBA 0, primary header LBA 1, primary array after it, backup array and header at the end); a partial region or a subset would leave the table inconsistent and W12's restore refuses it too, so dry run and apply agree; a restore can never name partition contents; names unique; never on a protected device (all operations are refused there). `write_ranges()` returns exactly those regions, labelled `protective MBR` / `primary GPT header` / `primary GPT entries` / `backup GPT entries` / `backup GPT header` plus `restore <name>`; no extra GPT ranges are added. The token op for authorization is `restore-table` (W04). The dry run prints a RESTORES finding and marks DESTRUCTIVE; it does NOT model the resulting partitions (defined by the backup) and does not compare current bytes to the backup, which is apply/ptbackup's job (skip of regions that already match). Not modelled: before/after partition diff for a restore; the manifest itself (digest must be re-verified at apply); journal contents; 4Kn is covered by a plan-level test only (ptbackup itself is host-tested only on 512).

## Before/after diff
`validate_and_apply()` applies the operations to an in-memory model and `diff()` lists each partition as unchanged, `+` created, `-` deleted or `~` changed. Foreign partitions that no operation targets must come out byte-identical or the engine raises.

## Dry-run output
Text (default) or `--json`. Always starts with `NOTHING WAS WRITTEN`. Contents: device + serial, authorized serial, plan hash, diff, operation list, write allow-list, findings (`DESTROYS`, `SHRINKS`, `WARN`), a `DESTRUCTIVE:` line, and the hash to supply to apply. Example: `tools/installer/example-plan.json`.

## Plan hash binding
`plan_hash = "sha256:" + sha256(canonical(plan minus approval))`. Canonical form: JSON, sorted keys, separators `,` `:`, UTF-8, no floats. The hash covers the `before` snapshot, so a plan is bound to one disk state.

`check_apply(plan, approved_hash, current_before)` must pass before any write:
1. plan hash equals the hash shown in the dry run and approved by the user;
2. the live disk snapshot equals `plan.before` (stale plan or device change fails; this is the TOCTOU defence together with W08's guard and the re-identification by serial);
3. the plan still validates.
Any difference means REFUSED; re-run the dry run.

## Write allow-list
`write_ranges(plan)` derives the byte ranges apply may write. They are sorted and NON-OVERLAPPING (identical and overlapping ranges merge; merely adjacent ones stay separate so a write straddling two allowed ranges is still denied, INV-20) because W08's `wg_allow` rejects overlaps; the third element is the labels joined by `; ` for display, and `write_range_labels()` / the dry-run JSON (`labels` list) carry them as a list. Labels are never authority for the guard. Consequence (W08): because adjacent ranges stay separate, one write can never span two ranges, so callers (restore, mkfs copy, table writers) must write per range, e.g. the protective MBR and the primary GPT header as separate writes. Contents: created/formatted extents, `metadata_ranges`, ESP files, protective MBR, primary GPT header and entries, backup GPT entries and header (exact for 512 and 4096 byte sectors). One plan has one device; the dry-run JSON names its by-id and serial next to the ranges. `before_digest(plan)` is the digest of the before-state (INV-17/18) and is shown in the dry run; the full list is hashed too. W12 journals and W08's guard derive from this list (INV-16). It is the input for the W08 write guard, default-deny. Deleting or resizing writes only table structures.

## Protected-serials list file
`load_protected_file()` uses the same format as W08's `wg_load_protected_file` (INV-57): one exact full serial per line, `#` comments and blank lines ignored, regular file only, lines under 256 bytes, at most 64 serials. An empty, blank, comment-only or truncated file is refused; the single line `!none` is the only way to say nothing is protected; `!none` mixed with serials is refused, and any other line starting with `!` is refused as an unknown directive (so `!none2` is not a serial; this matches the in-memory rule that serials may not start with `!`). The format is implemented twice (Python here, C in W08's guard), so drift is the risk. Shared vectors live in `tests/installer/vectors/protected-list.json` (file cases, exact-match cases, API type cases) and are run against both parsers (`tests/installer/vectors/test_protected_list_vectors.py` for Python; W08 for C). Matching is always exact over the full serial; a bare string passed as the list is refused because `serial in "ABC"` is a substring test. Evidence: host-tested; I also ran the accept/refuse side of the vectors against W08's C parser at f3463ab0 (29 of 29 agree; parsed sets are not compared on the C side).

## One form for "nothing is protected"
In memory the only way is the `NO_PROTECTED` sentinel (`plan.NO_PROTECTED`, same name and meaning as W04's `authparse.NO_PROTECTED`; recognised by class name `_NoProtected` so either object works until the two modules share one definition). In the list file it is the `!none` line, in C `wg_set_protected_none`. An empty list/tuple/set/frozenset is refused everywhere because a failed read could produce one. Non-empty lists must hold 1..64 exact serials (no padding, newline, leading `#` or `!`, under 96 chars). Duplicates collapse before the 64 limit.

## CLI
`python3 -I tools/installer/plan.py {dryrun PLAN [--json] | hash PLAN | check PLAN HASH | ranges PLAN | selftest}`; exit 1 with `REFUSED:` on any rejection.

## Open items / known limits
- `tools/installer/plan.schema.json` checks structure only; semantic rules live in code. The schema is not run by the selftest (no jsonschema dependency).
- `before` must come from a fake-disk snapshot tool (W02); this prototype does not read images itself.
- The apply step itself is not implemented; only its gate (`check_apply`).
- The hash is not a signature: it detects mismatch, not a malicious plan author. Authorization (04) covers consent.
- Dry-run of deletes assumes only table entries change; secure wipe is not modelled.

## Invariants (W01, docs/installer/00-overview.md)
| INV | How this engine supports it | Evidence |
|---|---|---|
| INV-02, INV-05 | by-id must be a real, non-traversing, non-kernel-name entry matching the serial | host-tested; symlink resolution on a real system NOT MODELLED |
| INV-03, INV-06, INV-07 | `wipe-table` needs serial confirmation, refused on protected devices and with foreign partitions present (plan-level only; the real authorization token is W04's) | host-tested |
| INV-11, INV-15, INV-17 | `plan_hash` over canonical JSON incl. `before`; `check_apply` | host-tested |
| INV-24 (override), INV-13 | each foreign delete is an `OVERRIDE` finding naming the partition and owner in the dry run | host-tested |
| INV-57 | `check_apply` refuses without a protected list; CLI refuses on an unreadable list file | host-tested |
| INV-14 | dry run only reads a JSON file, `/dev` refused | host-tested |
| INV-16 | `write_ranges()` is the guard's input, derived from the plan | host-tested |
| INV-18 | `check_apply` compares live snapshot to `plan.before` | host-tested |
| INV-24, INV-32 | format only on created partitions; foreign partitions must stay unchanged | host-tested |
| INV-25 | no resize op exists at all (design-only) | host-tested; resizer verification NOT MODELLED |
| INV-27 | overlap, bounds and alignment rejected | host-tested; duplicate-GUID NOT MODELLED |
Not covered here: INV-07/09/10/12 (W04), INV-19-22 (W08), INV-34-35 (W12).
