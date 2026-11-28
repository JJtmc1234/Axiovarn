<!-- SPDX-License-Identifier: MIT -->
# ax transactions: install, remove, upgrade, rollback

Status: draft 2 (L12-W05), reconciled with FORMAT.md (8e8a2810), TRUST.md (49d51078), CONFIG-SNAPSHOTS.md (3d3f9fdd) and UPDATES.md (e89c6095). Log events are defined in LOGGING.md. Config merge rules belong to CONFIG-SNAPSHOTS.md, signature checks and trust levels to TRUST.md, archive layout and hook names to FORMAT.md, service restart policy and pending state to UPDATES.md. Where this file and a sibling disagree, the owning sibling wins for its topic.

## Goals
- Every change to the installed system is one transaction with an id (`txn`), logged start to end.
- A failure before commit leaves the system exactly as it was.
- A failure during or after commit can be undone with `ax rollback <txn>`.
- Never force a reboot. Never silently overwrite user config (docs/PHILOSOPHY.md).
- No transaction is partially visible: files appear via atomic rename, per file.

## Terms
- **Root**: the install root, `/` by default, `--root DIR` for tests and image building.
- **Database**: `<root>/var/lib/ax/db/` holds the installed-package records (one directory per package: AXINFO copy, file list with hashes, install reason, repo, channel). Other state under `<root>/var/lib/ax/`: `lock`, `journal/`, `staging/`, `snapshots/`, `pristine/`, `pending/`, `state/` (DESIGN.md 5.2).
- **Staging area**: `<root>/var/lib/ax/staging/<txn>/`, on the same filesystem as the root so renames are atomic.
- **Journal**: `<root>/var/lib/ax/journal/<txn>.json`, the plan plus a record of each completed step. Plain JSON.
- **Snapshot**: the recovery snapshot of CONFIG-SNAPSHOTS.md section 3, id equal to the transaction id, stored in `<root>/var/lib/ax/snapshots/<txn>/`. It contains an `undo/` area used for fast rollback (see Snapshots below).

## Lock
One mutating transaction at a time: `<root>/var/lib/ax/lock`, taken with `flock(LOCK_EX|LOCK_NB)` and containing the pid and txn id. If held: fail with `E_LOCK` and show the holder. Everything that reads or writes the snapshot of a transaction (creating it, restoring from it, pruning it) happens while holding this lock, so a snapshot always describes a consistent state. `ax snapshot create`, `ax snapshot restore` and pruning are therefore transactions too (ops `snapshot`, `rollback`/`restore`, `prune`) with their own txn id. Read-only snapshot commands (`list`, `show`, `diff`) do not lock. A stale lock (pid gone, flock obtainable) is taken over after crash recovery (below). Read-only commands (query, list, verify, log) do not lock.

## Phases
All three operations (install, remove, upgrade) run the same phases. Each phase logs `txn.phase`.

1. **lock**: take the lock, create txn id, log `txn.begin`. Run crash recovery first if an unfinished journal exists.
2. **plan**: resolve dependencies, conflicts, pins and channels (axresolve). Log `txn.plan`. Show the plan. Ask for confirmation unless `--yes`. `--dry-run` stops here with exit 0. Nothing is changed.
3. **download**: fetch all needed archives to the package cache `<root>/var/cache/ax/pkg/` (DESIGN.md 5.2: archives are shared across repos and looked up by name, version and hash; indexes live in `/var/cache/ax/index/`, REPOSITORY.md; safe to delete, snapshot-referenced archives are protected by CONFIG-SNAPSHOTS.md 3.5). Already cached and hash-matching archives are reused. Log `pkg.download`. Network failure here: abort, nothing changed (`E_NETWORK`).
4. **verify**: check each archive's hash against the repo index and its signature per the repo's trust level (`strict`, `signed`, `hash-only`, TRUST.md). Then check the AXINFO inside matches the index (name, version, arch), and that every payload member, hook script (`@scripts/<name>`) and `AXCONFIG` path matches `AXFILES` (FORMAT.md validation rules). Log `pkg.verify` with the `trust` level used. Any failure: abort the whole transaction (`E_VERIFY`). Nothing is installed from an unverified archive unless the repo's configured trust level (`hash-only` with `allow-unsigned = yes`) explicitly allows it; this is logged with `trust` and warned on every run. The per-run override `--no-verify` (TRUST.md 4.1) is allowed but loud: it is shown in the plan, warned on every run, and logged as `trust.override`. A verify failure is `E_TRUST` when the cause is trust policy (unknown, untrusted, expired or revoked signer, serial rollback, missing required signature) and `E_VERIFY` for a bad signature or hash mismatch. A failure to create a required snapshot is `E_SNAPSHOT`; bad `AXCONFIG`, `ax.conf` or `pins.conf` is `E_CONFIG`.
5. **snapshot**: unless disabled by `snapshots.auto = false` (CONFIG-SNAPSHOTS.md 3.2; then a notice is printed and logged once per transaction), create the recovery snapshot inside the lock (see Snapshots). Log `snapshot.create`. Also check free disk space for staging plus snapshot; fail early with `E_DISK`, unless `snapshots.required = false` and only the snapshot lacks space, in which case warn and continue as CONFIG-SNAPSHOTS.md 3.5 says.
6. **stage**: extract each archive to the staging area. Reject archive entries that violate the FORMAT.md path rules (absolute, `..`, `.` or empty components, NUL, backslash), links escaping the root, and payload paths using the reserved suffixes `.axnew`, `.axsave`, `.axorig`. Check for file conflicts: a path owned by another installed package (not being removed or replaced in this transaction) is `E_CONFLICT`, abort. For each path in `AXCONFIG`, apply the CONFIG-SNAPSHOTS.md decision table (section 1.4) and, on conflict, ask or apply the configured policy (`config.conflict = keep|merge-auto|ask`). The decision is made here, while staging, so the prompt happens before any file under the root changes. Non-interactive runs resolve conflicts as keep. Write the journal with the full action list. Nothing under the root is modified yet.
7. **commit**: apply, in this order, recording each step in the journal as done:
   1. run `pre-*` scripts (see Scripts), in dependency order;
   2. for removes and upgrades, take files out of the removed old version (those not present in the new version) by renaming them into the snapshot's `undo/` area, not unlinking;
   3. for each file to install: write to a temp name in the destination directory, fsync, set mode/owner, then `rename()` over the target. Directories are created as needed. For config files the live file is first saved as `F.axsave` or the new one written as `F.axnew`, as decided in `stage` (CONFIG-SNAPSHOTS.md 1.3 and 1.9);
   4. update the database: new package record, file list, and config bookkeeping (`pristine_hash`, and `pristine_copy` under `/var/lib/ax/pristine/<pkg>/`), remove old ones;
   5. log `pkg.install` / `pkg.remove`, then `txn.commit` (fsync).
8. **post**: run `post-*` scripts, then compute the affected services (UPDATES.md 4.1: replaced executables and units, running processes using replaced files, AXINFO `Services` list) and apply the restart policy of UPDATES.md 4.3: default `ask`, critical services never restarted automatically, `--no-restart` restarts nothing. Services not restarted are recorded as pending (below). Log `service.restart` per service. A failing `post-*` script or service restart does not roll back by itself; it logs a warning/error, marks the service `stale` in pending state, and the transaction ends `ok` with warnings unless `--strict` (then it rolls back). Reasoning: files are already consistent, and a failing restart should not undo a security fix; this matches UPDATES.md 4.4. Rolling back because of a failed service is only offered to the owner, never automatic.
9. **unlock**: finalize journal, log `txn.end`, release the lock. Delete staging. Keep the journal and snapshot per retention rules.

AXINFO `Requires-Reboot` and kernel packages: `ax` never reboots and never asks for a reboot. It writes a pending item of kind `reboot` (below) and continues.

## Operation specifics

### Install
Adds packages (and dependencies not yet installed). Dependencies are installed with reason `dep`, the named targets with reason `explicit`. Installing an already installed package at the same version is a no-op unless `--reinstall`. Phases as above with `pre-install`/`post-install`.

### Remove
Removes the named packages. Refuses if an installed package still depends on it, unless `--recursive` (also removes now-unneeded `dep` packages) or `--force-deps` (explicit, logged at warn). Phases skip download, verify and the file-install steps of commit. Files recorded in the package's file list are removed, except:
- config files (listed in `AXCONFIG`) that the user modified: kept in place and listed; `kept` count logged. Unmodified ones are removed. `--purge` removes modified ones too, but after confirmation and only after moving them to `F.axsave` (CONFIG-SNAPSHOTS.md 1.8);
- directories that are not empty.
Other files whose hash differs from the recorded hash are user-modified: they are removed, but copied to the snapshot's `undo/` area first.
Scripts: `pre-remove`, `post-remove`.

### Upgrade
Replaces installed versions with newer (or, when pinned or downgrading explicitly, other) versions. Honors pins, channel (stable/dev) and the "no forced reboot" policy. For each package: the new files are installed, files in the old version but not the new are removed, config files follow CONFIG-SNAPSHOTS.md (events `config.keep`, `config.merge`, `config.replace`, `config.axnew_written`). Scripts: `pre-upgrade`/`post-upgrade` of the new version receive the old version in `AX_OLD_VERSION`. If a package has no upgrade scripts, remove/install scripts are NOT substituted; hooks must be explicit. Pins (`/etc/ax/pins.conf`) are hard constraints in the plan; a plan that violates one is refused, and `--ignore-pin` applies to one transaction only (CONFIG-SNAPSHOTS.md 2.3).
An upgrade of a running binary is safe because of the rename step: running processes keep the old inode. Affected services are listed in the plan and restarted in `post` (UPDATES.md decides which and when).

## Scripts
- Packages may carry `pre-install`, `post-install`, `pre-upgrade`, `post-upgrade`, `pre-remove`, `post-remove` in `scripts/` (names and hashing as in FORMAT.md section 5). Executable files with a `#!` line, run with `<root>` as chroot target when root is not `/`, with a minimal environment (`AX_TXN`, `AX_PKG`, `AX_VERSION`, `AX_OLD_VERSION`, `AX_ROOT`) and a timeout (default 120 s).
- Scripts must be idempotent: crash recovery may run them again.
- Failure of a `pre-*` script (non-zero exit or timeout): abort and roll back (`E_SCRIPT`). `post-*` failure: see phase 8.
- Each run is logged as `script.run` with exit code. Script output is stored in the journal directory, not in the JSONL log.
- Scripts run as root with the same privileges as `ax`, and signing does not limit them (TRUST.md threat model lists this as out of scope). The plan therefore lists which packages carry hooks, and shows the script text on request (`ax upgrade --show-scripts`). For packages from a repo that is not `strict`, or from a third-party repo, the plan marks the hooks explicitly. The exact prompt wording is TRUST.md's.

## Snapshots (used for rollback)
The recovery snapshot is defined by CONFIG-SNAPSHOTS.md section 3 (contents, retention, restore). This file fixes how it fits into a transaction.

- **Placement**: phase 5, inside the lock, after verify and before stage. A transaction that fails verify or resolve never creates a snapshot. A snapshot is therefore always taken on a state no other `ax` process can change.
- **Id**: the snapshot id is the transaction id (`YYYYMMDDTHHMMSSZ-<6 hex>`). CONFIG-SNAPSHOTS.md 3.3 proposed `<timestamp>-<txid>`; since the txn id already starts with the UTC timestamp, the doubled form is redundant and this file uses the txn id alone (open point for W06 to confirm).
- **Location and layout**: `<root>/var/lib/ax/snapshots/<txn>/` with `manifest.json`, `pins.conf`, `etc-ax/`, `config/<pkg>/<path>` as in CONFIG-SNAPSHOTS.md 3.3, plus one addition owned by this file: `undo/`.
- **`undo/`**: for each non-config path that the transaction replaces or removes, the previous file (hardlink when on the same filesystem and the file will be replaced by rename, otherwise a copy), listed with mode, owner, xattrs and hash in `undo/manifest.json`, together with the list of paths the transaction creates (deleted on rollback). It makes crash rollback independent of the network and the package cache. CONFIG-SNAPSHOTS.md restores payload from the package cache by name, version and hash; `undo/` is the faster local path and the cache is the fallback when `undo/` was pruned. `undo/` may be dropped after the transaction ended `ok` when disk space is short (the snapshot is then marked `undo: pruned` in `manifest.json`); it is never dropped for a failed or unfinished transaction.
- **Integrity** (TRUST.md section 12: hashed, not signed): the snapshot directory is root-only, mode 0700. `manifest.json` is written last, its SHA-256 is logged in `snapshot.create` (`manifest_sha256`), and the final hash is logged in `txn.end` as `snapshot_manifest_sha256` after the last manifest update (for example `undo: pruned`). Restore and rollback recompute the hash, compare it with the one in that transaction's `txn.end` (found in the log, or absent when the log was rotated away), and log `manifest_ok`. A mismatch is a warning and a prompt in interactive mode, `E_SNAPSHOT` with reason `manifest-hash` in non-interactive mode. A tampered manifest can still not install an unsigned package, because every archive fetched is verified per TRUST.md.
- **Config files** are not copied into `undo/`: the live user versions are already in `config/` of the snapshot, and `.axsave` files are made as CONFIG-SNAPSHOTS.md says.
- **Retention**: CONFIG-SNAPSHOTS.md 3.5 (union of the newest `snapshots.keep` and those younger than `snapshots.keep_days`; manual ones kept). The snapshot of an unfinished or failed transaction is never pruned automatically. Pruning is a transaction (op `prune`, event `snapshot.prune`).
- Filesystems with native copy-on-write snapshots may add a native snapshot and record its handle in `manifest.json`; the plain files remain the portable baseline.

## Pending state
Whatever a transaction could not finish applying is written, as plain files, in `<root>/var/lib/ax/pending/` (path proposed by UPDATES.md section 5, accepted here). One small JSON file per item, named `<kind>-<name>.json`, written atomically (temp + rename) in phase 8 while the lock is held:

| kind | name | created when | cleared when |
|---|---|---|---|
| `service` | unit name | service deferred, skipped, or failed to restart (`stale`) | service restarted, or process inspection finds no stale files |
| `session` | session id or `user` | replaced files used by a running session | session ends |
| `reboot` | `kernel` or package | new kernel or AXINFO `Requires-Reboot: yes` | system boots the new kernel |

Fields: `v` (1), `kind`, `name`, `pkg`, `ver`, `txn`, `reason`, `ts`, `action_taken` (`defer`, `skip`, `failed`, `no-restart`). The files are bookkeeping for `ax pending` and `ax status`, never a gate: no service refuses to start and no command refuses to run because of them. Creating or clearing one logs `pending.set` or `pending.clear`. `ax` re-detects staleness on demand, so the directory is a cache of facts that can be rebuilt. Rollback of a transaction removes the pending items that transaction created, then recomputes affected services for the files it restored (UPDATES.md section 9). Pending files are not part of the snapshot.

## Rollback
### Automatic (failure inside a transaction)
- Before commit started (phases 1 to 6): discard staging, release lock, `txn.end` result `failed`. System untouched. No snapshot restore needed.
- During commit (phase 7): log `rollback.begin`, undo the journal's completed steps in reverse order using the snapshot (`undo/` first, package cache as fallback), restore database records and pristine bookkeeping, remove files created by this transaction, put config files back from `.axsave` or the snapshot's `config/`, log `snapshot.restore`, `rollback.end`, `txn.end` result `rolled_back`. Scripts are not "un-run"; a failed `pre-*` stops before changes in most cases, and the rollback does not call `post-remove` for packages that failed to install.
- If rollback itself fails: log `E_ROLLBACK` at error level, keep journal, staging and snapshot, print exactly which paths are in doubt and the manual command `ax recover`. The lock stays until `ax recover` succeeds or the user runs it with `--force-unlock`.

### Manual
`ax rollback [<txn>]` (default: the latest transaction that ended ok). Restores package versions and files as they were before that transaction, using its snapshot. Preconditions:
- no later transaction touched the same packages, or the user passes `--cascade` to roll back later ones first (newest to oldest);
- snapshot still exists, else it fails with a clear message and suggests reinstalling the old version from the cache or repo (`ax install pkg=ver`), which works if the version is still available.
Files the user changed after the transaction are checked by hash; modified ones are kept and the old copy is stored next to them as `<name>.axnew` (same "never silently overwrite" rule and the reserved names of CONFIG-SNAPSHOTS.md 1.3). Config files go through the CONFIG-SNAPSHOTS.md 3.4 rules (keep, replace with `.axsave`, merge). `ax snapshot restore <id>` and `ax rollback <txn>` are the same code path; the first is the user-facing recovery command, the second addresses a transaction by id. Both take a pre-restore snapshot first, so a rollback is undoable. Manual rollback is itself a transaction (`op: rollback`) with its own id, log lines and snapshot.

## Crash recovery
A crash or power loss leaves a journal without `txn.end`. On the next mutating command, and at boot via `ax recover` (service, optional), `ax`:
1. takes the lock (stale lock allowed, see Lock);
2. reads the journal. If the journal never reached `commit`: delete staging, write `txn.end` result `aborted`;
3. if it was in `commit`: roll back with the snapshot (the default, because a half-applied set is not valid), write `txn.end` result `rolled_back`. With `--roll-forward` it finishes the journal's remaining steps instead, valid because staged files and the action list are persisted;
4. if it had reached `txn.commit` but not `post`: re-run `post` steps (scripts are idempotent), then `txn.end` `ok`.
Because every file change is an atomic rename and database updates are written to a temp file then renamed, each step is either fully done or not done.

## Concurrency and safety summary
- One writer lock; readers never block.
- No file is ever in a half-written state under its final name.
- Everything removed or replaced goes to the snapshot first, which also protects against user data loss.
- Disk space is checked before commit.
- All failures end in exactly one of: `ok`, `failed` (nothing changed), `rolled_back`, `aborted` (found by recovery).

## Exit codes
Implemented contract (phase 1, `tools/ax/axclient.py` and `axtxn.py`):

| Exit | Meaning |
|---|---|
| 0 | ok (also ok with warnings, which are printed and returned in `Result.warnings`) |
| 1 | any other failure: resolve, conflict, script, disk, internal, `rolled_back`, and a failed rollback (`E_ROLLBACK`, which is only visible in the log and the printed error, not in the exit code) |
| 2 | usage error |
| 3 | lock held (`E_LOCK`) |
| 4 | trust or verify failure (`E_TRUST`, `E_VERIFY`) |
| 5 | sandbox refusal (`E_SANDBOX`: host root, missing `.ax-root` marker, path outside the root, symlink escape, unsafe package or transaction name) |

The earlier design assigned 4 to "needs manual recovery" and 5 to "dry-run found changes (`--check`)"; neither exists in phase 1.

## Phase 1 status
Phase 1 is non-interactive: there is no confirmation prompt, the plan is applied as soon as it is resolved (`--dry-run` shows it and changes nothing; a dry run takes no lock and writes only to the log). Conflicts in config files resolve as `keep` (CONFIG-SNAPSHOTS.md 1.4).

Command line of phase 1 (global options go before the command): `--root DIR` or `$AX_ROOT` (required, never the host root), `--repo DIR|file://DIR`, `--channel stable|dev`, `--arch A`, `--keyring DIR`, `--log FILE` (default `<root>/var/log/ax/ax.jsonl`, or `$AX_LOG`), `--trust strict|signed|hash-only` (default `signed`), `--no-verify` and `--allow-reserved-names` (dev only, loud, logged as `trust.override`), `--dry-run`, and `--ignore-pin NAME` on install and upgrade. Commands: `init`, `install`, `remove`, `upgrade`, `list`, `verify`, `pin`.

Not in phase 1 (designed here, not implemented): `--yes`, `--force`, `--force-deps`, `--recursive`, `--strict` (the engine has a `strict` parameter, the command line does not), `--check`, `--purge`, `--reinstall`, `--no-restart`, `--roll-forward`, `--cascade`, `ax rollback`, `ax recover` and `ax snapshot ...`, service restarts and pending state, snapshot pruning and retention, the 1 GiB free-space guard, `snapshots.required`, interactive config merge. Automatic rollback and crash recovery (rolled back by default) work; recovery runs at the start of the next mutating transaction.

## Test cases (for W13/W14)
Host tests with `--root` in a temp dir:
1. install then remove leaves root identical to start (excluding database history);
2. verify failure on one of several packages: nothing installed, `txn.end` `failed`;
3. kill -9 (not a core-dumping signal) during commit at each journal step: recovery restores consistent state;
4. a user-modified config on upgrade is kept, new copy stored as `.axnew`; a declined merge equals keep (CONFIG-SNAPSHOTS.md 1.5); a missing config file is not recreated;
5. file conflict between two packages aborts before commit;
6. `pre-install` script exit 1 aborts with nothing changed (result `failed`, `E_SCRIPT`); `post-install` exit 1 gives ok with warning, `--strict` rolls back;
7. `ax rollback` after an upgrade restores old files and database; user-modified file kept with the old copy stored as `.axnew`;
8. second concurrent transaction fails with exit 3;
9. every transaction log has matching `txn.begin` and `txn.end` (LOGGING.md checklist);
10. `--no-restart` leaves `pending/service-*.json` and restarts nothing; a protected service is never restarted automatically;
11. a pin violated by the plan refuses the transaction with both pins named; `--ignore-pin` affects only that run;
12. snapshot creation, restore and prune happen only while the lock is held (second process gets exit 3).

## Open questions
- Whether `post` failures should default to rollback for packages marked critical (init, libc).
- Hardlink `undo/` vs. copying across filesystems when `/usr` is read-only mounted or separate; needs input from the image/boot design.
- Cache refresh triggers (ldconfig, icon and MIME caches) are not in FORMAT.md; for now packages do this from `post-*` hooks. Ask W02 whether a declarative trigger field is wanted.
- Snapshot id: resolved, txn id alone (W06 accepted in 34586254).
