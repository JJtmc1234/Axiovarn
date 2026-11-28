<!-- SPDX-License-Identifier: MIT -->
# 06 Bootloader and ESP design (T015, L09-W06)

Scope: how the installer puts Limine on a target disk (UEFI and legacy BIOS) without damaging other operating systems' boot entries or ESP contents, and how this is tested with a fake NVRAM and fake disks. INV-nn ids are owned by W01 (docs/installer/00-overview.md on branch agent/L09-W01). My BL-nn are design-level refinements; mapping: BL-01,02,07 -> INV-29; BL-03,04 -> INV-30; BL-05 -> INV-30/INV-31; BL-06,08 -> INV-31; BL-01,03 also INV-50 (W12: other OS boot entries and ESP files stay bootable until the commit record is durable, so our NVRAM write and manifest come last) (plus the plan-hash invariants W01/W05 own). Where BL-nn is stricter than an INV, the INV still governs and BL-nn is the testable detail.

Evidence labels: everything here is **design** unless marked. "host-tested" = `tests/installer/bootloader/test_fake_nvram.py` (7 tests, run on Mother with `python3 -I -m unittest discover -s tests/installer/bootloader`, no disks, no efivars). Limine facts were taken from `limine --help` (Limine 12.9.4 on Mother, read only, no device opened) and the repo's `scripts/mkiso.sh`. Nothing here has been run against an installed disk.

## 1. Hard rules (all tests and tools)
- Never open a real block device or real efivars. The fake NVRAM refuses paths under /sys, /proc, /dev and any path containing `efivars` (host-tested).
- The bootloader step only runs against a device/partition the authorization layer (W04) and write guard (W08) have already allowed, and only inside byte ranges/files listed in the plan hash (W05).
- Every bootloader write is a plan item, shown in dry-run, never a side effect.

## 2. Proposed invariants
- BL-01 Foreign ESP files are never modified or deleted. We only create files under `\EFI\axiovarn\` and a fallback file only if absent (see 3.2).
- BL-02 An existing `\EFI\BOOT\BOOTX64.EFI` (or any arch fallback) is never overwritten without a separate, explicit, per-file authorization showing its hash and what owns it. Default: leave it, rely on the NVRAM entry.
- BL-03 Foreign Boot#### entries and their relative order in BootOrder are never changed or deleted. Ours is added with an unused number (host-tested). Any change to which entry boots first needs an explicit prompt in every mode (INV-30; W01 open question 3 proposes never skipping it), shown in the plan.
- BL-04 Removal only deletes entries/files listed in our install manifest and still matching it (owner tag, description, path).
- BL-05 If NVRAM write fails or reads back wrong, the install does not claim success and does not roll back foreign state; it falls back to the removable path only if BL-02 allows, else reports "boots only via firmware menu".
- BL-06 BIOS install never runs on a disk that holds foreign boot code in its MBR unless that disk is explicitly authorized for BIOS boot code replacement; the first 440 bytes plus the sectors Limine touches are backed up first.
- BL-07 The ESP is never reformatted if it contains foreign files. We create an ESP only on a partition the plan creates (W07).
- BL-08 Dry-run lists every file, NVRAM variable and boot-sector write the bootloader step would make; apply == dry-run (plan hash).

## 3. UEFI path

### 3.1 ESP selection
1. Detection (W03) lists ESPs (GPT type C12A7328-F81F-11D2-BA4B-00A0C93EC93B, FAT32).
2. Default: reuse an existing ESP on the **same disk** we install to. It is mounted read-mostly; we add files only.
3. Multiple ESPs: ask; no guessing. Another disk's ESP is never chosen by default (it would couple our boot to the other disk and modify it).
4. No ESP: the plan creates one (default 1 GiB, 512 MiB minimum, per L09 decision; an existing usable ESP is reused and never resized or reformatted). Allowed only in free space or an authorized target.
5. ESP too full for ~2 MiB of our files: abort the bootloader step with a clear message; offer a separate new ESP, never delete foreign files to make room.
6. Mount type check: FAT32 with sane BPB, else refuse (do not "repair").

### 3.2 Files we write
- `\EFI\axiovarn\BOOTX64.EFI` (Limine UEFI binary from `$(limine --print-datadir)/BOOTX64.EFI`; AArch64/i686 per arch layer T013).
- `\EFI\axiovarn\limine.conf` (Limine looks next to its executable, then in standard locations; exact search order to be re-checked against the pinned Limine version, not verified here). The kernel/initrd live on the root partition or `/boot`, referenced by partition UUID, so the ESP stays small.
- Optional: `limine enroll-config` to bind the config's BLAKE2B hash into the EFI binary (integrity; owner can disable, PHILOSOPHY secure-defaults rule). Enrolling modifies our copy only.
- Fallback `\EFI\BOOT\BOOTX64.EFI`: INV-29 says we write only under our own directory, so this is **off by default**. It is an explicit, separately authorized plan item, allowed only if the file does not exist (removable-media case, broken NVRAM), and recorded in the manifest as ours.
- We never touch `\EFI\Microsoft`, `\EFI\ubuntu`, other dirs, `\EFI\BOOT\*` if present, or files at the ESP root.
- Writes go to a temp name in our directory then rename (FAT has no atomic rename guarantee across power loss; the manifest is written last, see W12).

### 3.3 NVRAM entry
Secure Boot handling below is design notes only, out of scope for the first release.
- Add a new `Boot####` using the lowest **unused** number, description "Axiovarn", device path = our ESP partition (by GPT partition GUID) + `\EFI\axiovarn\BOOTX64.EFI`.
- BootOrder: default is **leave BootOrder unchanged** (our entry exists and is reachable from the firmware boot menu). Putting ours first or last is a boot-order change and needs an explicit prompt every time (INV-30); the plan shows the before/after order. Foreign entries keep their relative order either way (BL-03, host-tested).
- Never set BootNext implicitly (a one-shot first boot into the new install is also a prompt). Never delete or rewrite foreign `Boot####`, `Driver####`, `Key####`, Secure Boot variables (db/KEK/PK), or vendor variables.
- Read back after writing: variable present, BootOrder contains it. If not, treat as failure (BL-05). Quirks to expect (modelled): firmware ignores/reorders BootOrder (`drop_order`), firmware prunes entries whose file is missing (`prune_missing`).
- Tool: `efibootmgr` on a real install, behind an abstraction (`NvramBackend`) with two implementations: `RealEfivars` (only in the final installer runtime, never in tests) and `FakeNvram` (tests). No code path in tests can select RealEfivars.
- Secure Boot: Limine's EFI binary is not signed by Microsoft CA. With Secure Boot on, the installer states that plainly, offers shim/MOK or owner key enrollment as a documented manual path, and never disables Secure Boot or edits PK/KEK/db itself.

### 3.4 Coexisting with other bootloaders (what we do about them)
- Detect (not modify) GRUB, systemd-boot, Windows Boot Manager, rEFInd, other Limine. Optionally add a chainload stanza for found Windows/Linux entries into **our** `limine.conf` (`protocol: efi` pointing at their file). This is read-only on their side. Owner can turn it off.
- The other OS may later overwrite BootOrder (Windows updates do this). Not our bug, but the doc for users says how to re-prefer ours: `axiovarn-bootctl` (to be designed, T012 package tooling) edits our entry only.

## 4. BIOS path (legacy)
- `limine bios-install <device> [GPT partition index]` writes stage-1 boot code into the MBR (not the partition table area, bytes 0..439) and stage-1.5 data into a gap/BIOS-boot partition; `limine-bios.sys` is copied to a filesystem the loader can read. On GPT the "partition index" form selects the BIOS boot partition (type 21686148-6449-6E6F-744E-656564454649). This is from `limine bios-install --help` plus Limine docs; **exact byte layout must be verified on a fake disk image before the tool is trusted** (host test TST-BL-BIOS, not yet written).
- Danger: this overwrites existing MBR boot code, which can be another OS's (GRUB stage 1, Windows MBR). Policy:
  - Before apply, copy sector 0 and the Limine-touched area to the recovery store (W12) and produce `--uninstall-data-file` (Limine supports `--uninstall` with a data file, which reverses the install). Both are in the manifest.
  - If MBR boot code is non-empty and not recognised as ours, BL-06: require explicit per-disk authorization naming the disk id+serial, and show what will be replaced.
  - Never pass `--force` (it disables Limine's safety checks). The installer does not expose it; a failed safety check aborts.
  - Prefer chain: if another bootloader owns the MBR, install Limine into its own partition boot sector / BIOS boot partition and add an entry to the existing loader only if the owner asks (we do not edit foreign configs by default; we print the exact lines instead).
- GPT + BIOS needs a BIOS boot partition (>= 1 MiB). Created by the plan only in free space; the layout (W14) must reserve it. 4K-sector disks: verify stage-1.5 sizing against the fake disk generator (W02) with 4096-byte sectors.
- Hybrid case (UEFI machine booting BIOS CSM) is not designed here beyond "do both if the owner asks".

## 5. Fake NVRAM model (`tools/installer/fakenvram.py`)
- State: entries {number: desc, esp, file, owner}, BootOrder list, BootNext, in a JSON file under a scratch dir.
- API used by the installer abstraction: `add_entry`, `remove_entry(num, owned)`, read-back via `entries`/`order`.
- Test helpers: `seed_foreign` (other OSes), `foreign_snapshot`/`foreign_order` (BL-03 oracle), write-failure injection (`fail_after`), firmware quirks `drop_order`, `prune_missing`.
- Limits (honest): it is not an EFI variable byte-accurate model (no load-option binary encoding, attributes, GUID namespaces, variable size limits, authenticated variables). Real firmware differs; real hardware testing is out of scope and needs JJ.

## 6. Tests

| ID | What | Level |
|---|---|---|
| TST-BL-01 | Fake NVRAM refuses real efivars/dev paths | host-tested (7 tests ok) |
| TST-BL-02 | Add entry: unused number, foreign entries and order unchanged | host-tested |
| TST-BL-03 | Remove only manifest-owned and still-matching entries | host-tested |
| TST-BL-04 | NVRAM write failure leaves foreign state intact | host-tested |
| TST-BL-05 | Quirks drop_order / prune_missing are detectable | host-tested (model only) |
| TST-BL-06 | ESP file plan: only `\EFI\axiovarn\*` (+ fallback if absent); fake ESP with foreign files byte-identical before/after | design, needs W02 fake disk + FAT writer |
| TST-BL-07 | Existing `\EFI\BOOT\BOOTX64.EFI` is never overwritten without per-file auth | design |
| TST-BL-08 | ESP full: abort without deleting foreign files | design |
| TST-BL-09 | BIOS install on fake disk image: only MBR 0..439 + declared gap/BIOS-boot ranges change (via W08 write guard audit log); partition table bytes 440..511 untouched | design; run only on a fake image file |
| TST-BL-10 | MBR with foreign boot code: refused without explicit authorization; backup + uninstall-data restore round trip | design |
| TST-BL-11 | QEMU/OVMF boot of a fake disk installed by this design, with a seeded second ESP entry | needs a bootable installer image; **not run** |

Fake-disk format and write-guard hooks must be agreed with W02, W08; plan items with W05; authorization with W04; recovery with W12.

## 7. Open questions: RESOLVED by L09 (2026-11-28)
1. ESP size: when we create an ESP, default 1 GiB, 512 MiB minimum allowed. If a usable existing ESP is found it is reused and never resized or reformatted.
2. Secure Boot/shim: **out of scope for the first release**. Section 3.3 is design notes only; the installer does not enrol keys or sign anything.
3. Limine pin: proposal is in agents/L09-W06/REPORT.md for Archie to place in docs/THIRD-PARTY.md (W06 does not edit that file).
4. BootOrder placement: INV-30, always prompt; default choice in the dialog is for W13 UX (proposal: "leave" when another OS is detected).

**BIOS byte layout is UNVERIFIED** until a run against a fake disk image exists (TST-BL-09/10). Treat section 4 as intent, not fact.
