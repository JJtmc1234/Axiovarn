<!-- SPDX-License-Identifier: MIT -->
# ax: config files, version pins, recovery snapshots

Status: draft 2 (T012, phase 1, L12-W06), reconciled with W15 review report 1, FORMAT.md, TRANSACTIONS.md and LOGGING.md. Part of the `ax` package manager spec set.
Sibling specs: DESIGN.md, FORMAT.md, REPOSITORY.md, TRUST.md, TRANSACTIONS.md, LOGGING.md, UPDATES.md.
Where this file needs a field or step from a sibling spec, it is marked **[dep: FILE]** and must be reconciled once that spec is final.

Principle (docs/PHILOSOPHY.md): the computer belongs to its owner. `ax` never silently overwrites a configuration file, never forces a choice, and always keeps a way back.

## 1. Config file handling

### 1.1 Declaring config files
The canonical declaration is the `AXCONFIG` member of the package archive (FORMAT.md section 4): one absolute installed path per line, each also in `AXFILES`. There is no `config` list in AXINFO. Entries are `<path> [key=value ...]`; the flags are defined by FORMAT.md section 4 and are:
- `noreplace=true|false` (default true): the rules of this file apply. `noreplace` off is for generated caches the owner is not expected to edit; the file is then replaced like payload, with `F.axsave` made if the live file differs from the pristine one. Needs a justification in package review.
- `managed=none|declarative` (default none): `declarative` means the file belongs to the declarative config layer (1.10).
Unknown flags are an error. Config files are plain files on disk, never hidden in a database. Every other file in the package is payload and is replaced freely on upgrade. A path under `/etc` is not config unless listed.

### 1.2 Bookkeeping
For each installed config file `ax` records, in the package database **[dep: TRANSACTIONS.md]**:
- `pristine_hash`: sha256 of the file exactly as the package shipped it.
- `pristine_copy`: the shipped content, stored at `/var/lib/ax/pristine/<pkg>/<path>` (used as the merge base).
- `version`: package version that shipped it.

The user's live file is never touched by bookkeeping. "Modified" means sha256(live file) != `pristine_hash`.

### 1.3 Reserved names
Alongside a live config file `F` exactly these suffixes are reserved:
- `F.axnew`: the new shipped version, stored next to the live file when the user's file was kept. Also used by rollback (TRANSACTIONS.md) when a file changed after the transaction: the old copy is stored as `F.axnew`.
- `F.axsave`: backup of the live file made before any change `ax` applies to it (merge result, replace, remove).
- `F.axorig`: copy of a file that existed before the package was first installed (1.7).

There is no `.ax-old` suffix. Where drafts used it, use `.axnew` (the other version stored next to the kept one) or `.axsave` (backup of what was replaced). Packages must not ship payload paths with these suffixes: FORMAT.md rejects them at build time and TRANSACTIONS.md rejects them at stage time. At most one file of each suffix exists per `F`; if one already exists, `ax` writes `F.axnew.1`, `F.axnew.2` and so on rather than overwriting it (same for `.axsave`).

### 1.4 Upgrade decision table
Let `P_old` = stored pristine hash, `P_new` = hash of the new shipped file, `L` = hash of the live file.

| Live file | Shipped change | Action |
|---|---|---|
| L == P_old (unmodified) | P_new != P_old | Replace with new file. `F.axsave` made. Logged. |
| L == P_old | P_new == P_old | Nothing. |
| L != P_old (user edited) | P_new == P_old | Keep user file. Nothing to merge. |
| L != P_old | P_new != P_old, L == P_new | Keep. User already has the new content. Update stored pristine. |
| L != P_old | P_new != P_old, L != P_new | **Conflict**: interactive merge (1.5). |
| File missing | any | Respect the deletion: do not recreate. Store new as `F.axnew`, report once. |
| File not in old package, present on disk (unowned) | new package ships it | Conflict, treated as in 1.7. |

Only the conflict row involves a decision. Everything else is deterministic and always logged.

### 1.5 Interactive merge
On conflict, with a terminal attached, `ax` offers per file:

1. **keep** (default): keep the user's file, store the shipped one as `F.axnew`. Safe default if the user presses Enter, answers `n`, or the prompt is interrupted.
2. **merge**: three-way merge of base (`pristine_copy` of the old version), ours (live file), theirs (new shipped file). Non-overlapping changes merge cleanly. Overlaps are written with conflict markers (`<<<<<<<`, `=======`, `>>>>>>>`) into a temporary file opened in `$EDITOR` (falls back to `nano`, then `vi`). Result is applied only if the user confirms and no markers remain, otherwise treated as **keep**.
3. **replace**: install the new file. Live file saved first as `F.axsave`. Requires explicit selection, never a default.
4. **diff**: show unified diff (live vs new, and old-shipped vs new-shipped) and re-prompt.
5. **skip all / keep all**: apply the keep action to every remaining conflict in this transaction.

If the user declines (answers no, quits, or the session ends), the result is exactly **keep**: the user's file is untouched and the new file is stored separately as `F.axnew`. Declining never aborts the package upgrade, and the stored pristine hash/copy advance to the new version so later upgrades merge against the right base. At the end `ax` prints a summary list of every `.axnew` left behind.

`ax` never uses the word "overwrite" for an action it takes on a modified file without an explicit `replace` selection.

### 1.6 Non-interactive mode
With no terminal, or with `--no-confirm`/`--non-interactive`, conflicts resolve as **keep** and `.axnew` is written. A policy option `config.conflict = keep | merge-auto | ask` (system default `ask`; `merge-auto` applies clean three-way merges and falls back to keep on any overlap) can be set in `/etc/ax/ax.conf`. There is deliberately no policy value that replaces user-modified files without asking.

### 1.7 First install over existing files
If a package ships a config file that already exists on disk and is not owned by any package:
- identical content: adopt it, no prompt.
- different content: treat as conflict with an empty base. Choices are keep (new copy saved as `F.axnew`), replace (old content saved as `F.axorig`), diff. Default keep.

### 1.8 Removal
- `ax remove pkg`: unmodified config files are removed. Modified ones are kept in place (and listed), not deleted.
- `ax remove --purge pkg`: modified config files are moved to `F.axsave` before removal, after confirmation. Never deleted without a recoverable copy.
- Removing the package forgets `pristine_*` bookkeeping only after the live files are dealt with.

### 1.9 Atomicity
Writes of config files use write-to-temp in the same directory, fsync, then rename. A crash leaves either the old or the new file, never a partial one. `.axnew`/`.axsave` are created before the live file changes.

### 1.10 Declarative layer
The optional declarative config layer (docs/ARCHITECTURE.md) is a separate mechanism. If a file is managed by it, the package marks it `managed=declarative`, `ax` does not merge it, and always delivers the shipped version as `F.axnew` for the declarative tool to consume.

### 1.11 Tools for the owner
- `ax config list`: show all `.axnew`, `.axsave`, `.axorig` files and which package they belong to.
- `ax config diff <file>`, `ax config merge <file>`, `ax config accept <file>` (use the new one, saving the old as `.axsave`), `ax config drop <file>` (delete the `.axnew`), `ax config restore <file>` (from `.axsave`).
All are logged **[dep: LOGGING.md]**. Nothing complains forever: `ax config list` is informational and no service refuses to boot because `.axnew` files exist.

## 2. Version pins

A pin tells `ax` not to move a package away from a state the owner chose. Pins are owner decisions and are never removed or changed by `ax` itself, by a repository, or by an update.

### 2.1 Storage
Plain text file `/etc/ax/pins.conf`, one pin per line, `#` comments allowed, editable by hand with any editor:

```
# <package> <constraint> [# reason]
linux         = 6.12.4         # known good with my GPU
openssl       >= 3.2, << 3.3
firefox       hold             # no version change at all
libfoo        repo=core        # only accept from core
libbar        channel=stable   # never take from dev
```

`ax pin add/remove/list` edits this file, keeping comments and order. (`ax hold pkg` is shorthand for `ax pin add pkg hold`.) System-wide settings live in `/etc/ax/ax.conf`, `key = value` lines with dotted keys (`config.conflict`, `snapshots.auto`, `snapshots.required`, `snapshots.keep`, `snapshots.keep_days`), no INI sections.

### 2.2 Pin kinds and operators
Version operators are exactly those of FORMAT.md section 2.3: `<<` (strictly less), `<=`, `=`, `>=`, `>>` (strictly greater), compared with the FORMAT.md version ordering. A bare `<` or `>` is a syntax error in pins.conf, so it can never silently mean `<=`. Several comparisons on one line are ANDed with commas.
- `NAME OP V[, OP V...]`: version constraint.
- `hold`: keep the installed version; no upgrade, no downgrade, no removal by dependency cleanup.
- `repo=NAME`: only versions from that repository.
- `channel=stable|dev`: only versions from that channel (REPOSITORY.md).
Multiple lines for one package are ANDed.

Resolver semantics (for the axresolve owner): a pin is a predicate on candidate (name, version, repo, channel). Candidates failing it are removed before solving. `hold` on an installed package leaves exactly the installed version as the only candidate. A package with a pin that no candidate satisfies is "unsatisfiable by pin": the plan is refused with `E_PIN` naming the pin line, unless the package is not needed by the transaction.

### 2.3 Behavior
- Upgrades skip a pinned package and report it as "held by pin". It is never silently upgraded.
- Dependency resolution treats pins as hard constraints (`E_PIN`). If an upgrade of A requires a version of B that violates B's pin, the transaction is refused with a message naming both pins and the exact line to change. `ax` never relaxes a pin to make a solution work.
- Explicit override: `ax install --ignore-pin pkg` ignores pins for that one transaction only, after confirmation. The pin file is unchanged.
- Pins on packages that are not installed apply to future installs.
- A pin that cannot currently be satisfied (version vanished from repos) produces a warning, never a removal.
- Security note: a pin can keep a vulnerable version. `ax` warns when an advisory exists for a pinned version **[dep: UPDATES.md]**, but still obeys the pin.
- Snapshots (section 3) record the pin file so rollback restores pins with the system state.

## 3. Recovery snapshots

A recovery snapshot is a restorable record of package-managed state taken before `ax` changes the system.

### 3.1 What is captured
Every snapshot has a manifest and, depending on level, content:
- Always (manifest, small): installed package list with versions, repos and channel, `/etc/ax/` (ax.conf, repos, pins.conf, keys list), the transaction id, timestamp, ax version.
- Config content: all files declared `config` by affected packages, as they are live right now (the user's versions).
- Package payload: restoring old binaries comes from the package cache (3.5) by name+version+hash; the snapshot stores references, not copies, unless the cached archive is gone, in which case the snapshot is marked `partial` and `ax` says so.
- Not captured: user data (`/home`, databases, logs), non-managed files. `ax` states this in `ax snapshot create` output.

### 3.2 When taken
- Automatically before every transaction that installs, removes or upgrades packages. It is created inside the transaction lock, in phase 5 (after resolve and verify, before stage), so a failed resolve or verify makes no snapshot. It is part of the transaction record (TRANSACTIONS.md).
- Manually: `ax snapshot create [label]`. `create`, `restore` and `prune` are transactions with their own txn id and lock; `list`, `show` and `diff` take no lock.
- Opt-out is explicit configuration (`snapshots.auto = false`), never a silent default, and `ax` prints a notice once per transaction when disabled.

### 3.3 Storage
`/var/lib/ax/snapshots/<id>/` with `manifest.json`, `pins.conf`, `etc-ax/`, `config/<pkg>/<path>`, and `undo/` (hardlinks of non-config files the transaction replaced or removed, plus an undo manifest; this makes crash rollback work offline per TRANSACTIONS.md. The package cache by hash, section 3.1, is the fallback if `undo/` was pruned). Plain files, inspectable with normal tools. When the filesystem supports snapshots (copy-on-write), `ax` may additionally take a filesystem snapshot and records its handle in the manifest, but the plain-file snapshot is always the portable baseline. `<id>` is the transaction id (`YYYYMMDDTHHMMSSZ-<6 hex>`), which already starts with the UTC timestamp.

### 3.4 Restore
- `ax snapshot list`, `ax snapshot show <id>`, `ax snapshot diff <id>`.
- `ax snapshot restore <id>`: computes the plan (package versions to install/downgrade/remove, config files to put back, pins to restore), shows it, asks for confirmation, then runs it as a normal logged transaction. A pre-restore snapshot is taken first, so restore is itself undoable.
- Config files restore through the same rules as section 1: a file edited after the snapshot is not overwritten silently; the user chooses keep, replace (old content saved as `.axsave`) or merge.
- Restore of a `partial` snapshot restores what it can and lists what it cannot.
- Restore works offline when the needed archives are in the cache; otherwise it fetches by hash and verifies signatures per TRUST.md **[dep: TRUST.md]**.
- Recovery from a system that will not boot: `ax snapshot restore --root /mnt/target <id>` works from a recovery environment against another root, using only the plain files above.

### 3.5 Retention
Owned by this file; TRANSACTIONS.md refers here.
- Keep the union of: the newest `snapshots.keep` snapshots (default 10) and every snapshot younger than `snapshots.keep_days` (default 30). Anything outside both is prunable. Manual snapshots with a label are never pruned automatically. The snapshot of an unfinished or failed transaction is never pruned automatically.
- `undo/` (3.3) may be dropped from an `ok` transaction's snapshot when disk is short; manifest then says `undo: pruned`.
- Package cache entries referenced by retained snapshots are protected from `ax cache clean`.
- Pruning is a transaction (op `prune`, event `snapshot.prune`). It needs no confirmation for automatic snapshots.
- Free-space guard: when the volume has under 1 GiB free, `ax` warns and skips the snapshot, but never fails an update for that unless `snapshots.required = true` (then `E_SNAPSHOT`).

### 3.6 Interaction with failed transactions
Rollback of a failed transaction **[dep: TRANSACTIONS.md]** uses the same snapshot as its source of truth for config files and package set, so a half-applied upgrade returns to the recorded state.

## 4. Logging
Every decision in this document is a JSONL event (LOGGING.md has the field tables). Events owned here: `config.keep`, `config.merge`, `config.replace`, `config.axnew_written`, `snapshot.create`, `snapshot.restore`, `snapshot.prune`, `pin.set`, `pin.clear`, `pin.skip`, `pin.override`. Config events carry `txn`, `pkg`, `path`, `interactive`, and the hashes `old_pristine`, `new_pristine`, `live`; `config.replace` adds `saved`.
Error codes used here: `E_PIN` (plan violates a pin, or a pin is unsatisfiable), `E_SNAPSHOT` (snapshot required but cannot be made, or restore impossible), `E_CONFIG` (invalid AXCONFIG or ax.conf/pins.conf syntax; for pins.conf the message names the line). The `config.conflict` event of earlier drafts is dropped. `key.import/revoke` and `repo.add` belong to TRUST.md and REPOSITORY.md.

## 5. Non-goals
- Backing up user data. That is a separate backup tool.
- Merging non-text config files (binary, databases): these are always keep + `.axnew`.
- Live-system filesystem-level rollback of running services (see UPDATES.md for restarts).

## 6. Status of earlier open questions
1. Reserved suffixes: closed here (1.3). FORMAT.md 1.3 should reject them in payloads (W02 to confirm).
2. Snapshot lock and id: resolved with W05, id = txn id.
3. AXINFO field names: resolved, `AXCONFIG` member with `noreplace` and `managed` flags (1.1, FORMAT.md section 4).
4. W07: advisory source for the pin security warning. Open.
5. Snapshot manifests are hashed, not signed (TRUST.md section 12, W04): the snapshot directory is root-only 0700 and the manifest's SHA-256 is recorded in the transaction log. Restore still verifies every fetched package per TRUST.md, so a tampered manifest cannot get an unsigned package installed. Closed.
