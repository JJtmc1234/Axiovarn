<!-- SPDX-License-Identifier: MIT -->
# ax design overview

Status: draft 4, owner L12-W01 (T012). Section 5 (authoritative paths and ax.conf schema) is reconciled with the sibling drafts as of branch heads W02 b1119ffb, W03 718240db, W04 fd5298c0, W05 06868f76, W06 0893b842, W07 0dca498c, W08 d4e0dfea (read only, nothing executed). Detailed specs live in sibling documents and win on conflict for their own topic:
FORMAT.md, REPOSITORY.md, TRUST.md, TRANSACTIONS.md, LOGGING.md, CONFIG-SNAPSHOTS.md, UPDATES.md, RESOLVER.md.
**Exception: section 5 of this file (paths and configuration files) is authoritative. Siblings conform to it.**
Otherwise this file gives the shape of the whole system and the shared vocabulary.

## 1. Overview

`ax` is the package manager of Axiovarn (formerly `ppm`). It installs, removes, upgrades and
inspects packages, binary first, source later. It follows docs/PHILOSOPHY.md: the computer belongs
to its owner.

Requirements (CEO directive, docs/DECISIONS.md Q79 and Q91; see agents/L12/T012-PLAN.md):

- Official Multiverse repositories `core`, `extra`, `testing`, plus independent third-party repositories.
- Configurable trust and signature verification, per repository.
- Stable and dev channels.
- A transaction log, recovery snapshots and version pins.
- Updates never force a reboot and never run unasked. Affected services are restarted; live kernel patching is a later goal.
- User configuration is never silently overwritten.
- Package files, metadata, indexes and logs are plain inspectable files wherever practical.
- Ordinary package management never depends on AI, a network account or telemetry.

The first implementation is host-side Python 3 (stdlib only) in `tools/ax/`, tested in `tests/ax/`.
It is a prototype of the formats and algorithms. Running on Axiovarn itself comes later.

## 2. Components

| Component | Role | Owning spec | Prototype tool |
|---|---|---|---|
| Package archive | One `.axpkg` file (tar + xz): payload plus metadata | FORMAT.md | axpkg.py |
| Metadata (AXINFO, AXFILES, AXCONFIG), dependency syntax, version comparison | Fields and rules | FORMAT.md | axmeta.py |
| Repository, index (`INDEX`, `INDEX.meta`), mirrors | Directory tree plus signed index over file or HTTP(S) | REPOSITORY.md | axrepo.py |
| Channels (`stable`, `dev`) | Separate trees per repository | REPOSITORY.md | axrepo.py |
| Trust store, signatures, revocation | Keys, per-repo trust level, threat model | TRUST.md | (none yet) |
| Resolver | Request + installed state + indexes + pins gives an ordered plan | RESOLVER.md (W08, in progress) | axresolve.py |
| Transaction engine | Nine phases, journal, rollback, local database | TRANSACTIONS.md | (none yet) |
| Log | Append-only JSONL record of every transaction | LOGGING.md | axlog.py |
| Config files and interactive merge | Pristine copies, `.axnew`/`.axsave`/`.axorig`, merge rules | CONFIG-SNAPSHOTS.md | (none yet) |
| Pins | Version and repository holds, `pins.conf` | CONFIG-SNAPSHOTS.md | axresolve.py consumes |
| Recovery snapshots | Taken inside the transaction lock, restorable offline | CONFIG-SNAPSHOTS.md (policy), TRANSACTIONS.md (undo area) | (none yet) |
| Update policy, service restarts, pending state | When updates happen, no forced reboot, live patching later | UPDATES.md (policy), TRANSACTIONS.md (pending file format) | (none) |

"None yet" means no prototype exists in tools/ax at the time of this draft. Only the host-side Python prototypes in phase 2 are planned; the on-target implementation is later work.

## 3. Glossary

- **Package**: a versioned archive with metadata and a file payload.
- **AXINFO**: the metadata block of a package (name, version, dependencies, and so on).
- **Repository (repo)**: a named collection of packages with a signed index.
- **core / extra / testing**: the official repositories. core is the base system, extra is optional software, testing holds candidates before promotion.
- **Third-party repo**: independent, user-added, never trusted by default.
- **Channel**: a release stream of a repository, `stable` or `dev`.
- **Index**: the repository file listing packages, versions, hashes and sizes.
- **Trust level**: the per-repository policy for signature checking.
- **Key / keyring**: a public key used to verify signatures, and the set of those keys.
- **Revocation**: marking a key or package version as no longer acceptable.
- **Transaction**: one atomic unit of install/remove/upgrade steps.
- **Plan**: the resolver's output, an ordered list of transaction steps.
- **Pin**: a user rule that holds a package at a version or from a repository.
- **Snapshot**: a recovery point of the package database and configs taken before a transaction.
- **Config file**: a package file marked as user-editable, handled by the merge rules.
- **Provides / conflicts / depends**: virtual names a package offers, packages it cannot coexist with, packages it needs.
- **Host**: the machine running `ax` (Mother's tooling during development, Axiovarn later).

## 4. Data flow

`ax update` refreshes indexes and is separate from changing the system. A transaction (install, remove, upgrade) then runs the nine phases of TRANSACTIONS.md, which owns the details:

1. **Sync** (own command, `ax update`, no lock on the package database). For each enabled repo and channel fetch `INDEX.meta`, then `INDEX` and its signature if the serial changed. Verify per the repo's trust level (TRUST.md). A failing index is rejected and the previous one stays.
2. **lock**. Take the transaction lock, create the txn id, run crash recovery if a journal is unfinished.
3. **plan**. The resolver combines the request, the installed database, the indexes, pins and channels. It produces a plan or a readable reason why none exists. The plan is shown and confirmed (`--yes` is explicit). `--dry-run` stops here.
4. **download**. Fetch archives into the package cache. Nothing on the system changes.
5. **verify**. Check hashes and signatures per trust level, and the archive against its own AXFILES. Any failure aborts the transaction.
6. **snapshot**. Recovery snapshot, inside the lock.
7. **stage**. Extract to the staging area, check file conflicts, decide config-file actions (any prompt happens here, before the root changes).
8. **commit**. Pre-scripts, atomic per-file renames, database update, log `txn.commit`.
9. **post**. Post-scripts, then affected services are handled per UPDATES.md and anything not applied becomes a pending item. **unlock** ends the transaction.

A failure before commit leaves the system as it was. A failure later is undone with `ax rollback <txn>`.

```
  ax update: repo INDEX --verify--> cache
  request ---------------------+
  installed db / pins / cache --+--> plan --> confirm
                                        |
   lock > plan > download > verify > snapshot > stage > commit > post > unlock
                                                          |          |
                                                      journal     pending/ + services
                                  every phase ----------> log (JSONL)
```

## 5. Paths and configuration files (authoritative)

This section decides every path ax reads or writes. If a sibling spec shows a different path or file layout, the sibling changes. Paths are relative to the install root, `/` by default and `--root DIR` for tests, image building and recovery. Everything is a plain file. "Rebuildable" means safe to delete.

### 5.1 Configuration (`/etc/ax/`)

| Path | Purpose | Owning spec |
|---|---|---|
| `/etc/ax/ax.conf` | Global ax settings | this section for the format; keys listed in 5.3 by their specs |
| `/etc/ax/repos.d/<name>.conf` | One file per repository: `core`, `extra`, `testing`, and each third-party repo | REPOSITORY.md |
| `/etc/ax/keys/trusted/<keyid>.pub`, `.meta` | Trusted public keys and their metadata | TRUST.md |
| `/etc/ax/keys/revoked/<keyid>.rev` | Revocation records | TRUST.md |
| `/etc/ax/pins.conf` | Version and repository pins | CONFIG-SNAPSHOTS.md |

Private keys never live under `/etc/ax/keys/`. The trust key paths are no longer "to be confirmed": `/etc/ax/keys/` is the location.

### 5.2 State, logs and cache

| Path | Purpose | Rebuildable | Owning spec |
|---|---|---|---|
| `/var/lib/ax/db/` | Installed-package records: one directory per package with AXINFO copy, file list with hashes, install reason, repo and channel | no | TRANSACTIONS.md |
| `/var/lib/ax/lock` | Transaction lock (flock), holds pid and txn id | yes | TRANSACTIONS.md |
| `/var/lib/ax/journal/<txn>.json` | Plan plus completed steps of a transaction | kept per retention | TRANSACTIONS.md |
| `/var/lib/ax/staging/<txn>/` | Extraction area, same filesystem as the root, deleted at the end | yes | TRANSACTIONS.md |
| `/var/lib/ax/snapshots/<txn>/` | Recovery snapshot, id equals the txn id; contains `manifest.json`, `pins.conf`, `etc-ax/`, `config/`, `undo/` | no, pruned by retention | CONFIG-SNAPSHOTS.md (what and when), TRANSACTIONS.md (`undo/` and lock) |
| `/var/lib/ax/pristine/<pkg>/<path>` | Shipped copy of each config file, base for the three-way merge | no | CONFIG-SNAPSHOTS.md |
| `/var/lib/ax/pending/<kind>-<name>.json` | Pending services, sessions, reboot (kind `service`, `session`, `reboot`) | yes (rebuilt by `ax pending`) | policy UPDATES.md, file format TRANSACTIONS.md |
| `/var/lib/ax/state/<repo>.<channel>` | Highest `Serial` seen (index and `REVOKED`), rollback protection; kept apart from the cache | no (deleting it only disables rollback protection until the next fetch) | REPOSITORY.md |
| `/var/cache/ax/index/<repo>/<channel>/<arch>/` | Downloaded `INDEX`, `INDEX.meta`, `REVOKED` and their signatures | yes | REPOSITORY.md |
| `/var/cache/ax/pkg/` | Downloaded package archives, shared by all repos and looked up by name, version and hash (snapshots and rollback need this) | yes | TRANSACTIONS.md |
| `/var/log/ax/ax.jsonl` (+ `.1` to `.8`) | Transaction log. Non-root: `$XDG_STATE_HOME/ax/ax.jsonl` | no | LOGGING.md |

Decisions made here: archives go in `/var/cache/ax/pkg/` because snapshots and rollback look them up across repos (REPOSITORY.md draft 3 already agrees); indexes go in `/var/cache/ax/index/` (same); the installed database is `/var/lib/ax/db/`; the snapshot directory name is the bare txn id.

### 5.3 `ax.conf` master schema

**Style (L12 ruling, all specs conform):** one parser for `ax.conf` and `repos.d/<name>.conf`. Plain text, one `key = value` per line, full-line comments starting with `#` (no inline comments, no `;`), no `[section]` headers. Namespaces are dotted keys (`log.path`, `snapshots.auto`). Words inside a key use underscores, never hyphens. Lists are comma separated unless a key says otherwise; booleans are `true`/`false` (`yes`/`no` also accepted). Unknown keys are ignored with a warning; absent keys use the defaults below. A syntax error is `E_CONFIG` with the line number. `repos.d/<name>.conf` uses the same syntax with `repo.` keys (see below). `ax.conf` is itself a config file: a package update never overwrites a modified one (CONFIG-SNAPSHOTS.md rules).

Each key is defined by exactly one spec, listed in the last column. This table carries name, type and default only. If it disagrees with the owning spec on meaning, the owning spec wins; if it disagrees on name, this table wins and the spec is changed.

| Key | Type / values | Default | Defined in |
|---|---|---|---|
| `log.path` | path | `/var/log/ax/ax.jsonl` (root), `$XDG_STATE_HOME/ax/ax.jsonl` otherwise | LOGGING.md |
| `log.max_size` | size | `16MiB` | LOGGING.md |
| `log.keep` | integer, rotated files | `8` | LOGGING.md |
| `snapshots.auto` | bool | `true` | CONFIG-SNAPSHOTS.md 3.2 |
| `snapshots.required` | bool | `false` | CONFIG-SNAPSHOTS.md 3.5 |
| `snapshots.keep` | integer | `10` | CONFIG-SNAPSHOTS.md 3.6 |
| `snapshots.keep_days` | integer | `30` | CONFIG-SNAPSHOTS.md 3.6 |
| `config.conflict` | `keep`, `merge-auto`, `ask` | `ask` | CONFIG-SNAPSHOTS.md 1.6 |
| `updates.check` | `manual`, `daily`, `weekly` | `manual` | UPDATES.md 2.1 |
| `updates.download` | `manual`, `background` | `manual` | UPDATES.md 2.1 |
| `updates.restart` | `ask`, `auto-safe`, `never` | `ask` | UPDATES.md 4.3 |
| `updates.restart_safe_services` | comma separated service names | empty | UPDATES.md 4.3 |
| `updates.protected_services` | comma separated service names | empty (plus built-in critical set) | UPDATES.md 4.3 |
| `updates.keep_kernels` | integer | `2` | UPDATES.md (open) |
| `updates.unattended` | bool, needs the `unattended.*` keys | `false` | UPDATES.md 2.1 |
| `unattended.select` | `security`, `repo:<name>`, `pkg:<name>`, comma separated | `security` | UPDATES.md 2.1 |
| `unattended.restart` | `never`, `auto-safe` | `never` | UPDATES.md 2.1 |
| `defaults.channel` | `stable`, `dev` | `stable` | REPOSITORY.md 8 |
| `defaults.trust` | `strict`, `signed`, `hash-only` | `signed` (for repos that omit `trust`; third-party default, TRUST.md) | TRUST.md 4 |
| `defaults.on_expired` | `warn`, `fail` | `warn` | REPOSITORY.md 6 |
| `defaults.mirror_order` | `list`, `random`, `fastest` | `list` | REPOSITORY.md 10 |
| `defaults.allow_unsigned` | bool | `false` | TRUST.md 4 |

Notes:
- `defaults.*` applies only to keys a repo file leaves out. A repo file always wins. `allow_unsigned = true` globally is allowed but logged at warn on every run (TRUST.md).
- The restart and unattended keys are system policy for the administrator. There is no per-user override.
- Conformance (as of the heads named in the status line, by reading): LOGGING.md, CONFIG-SNAPSHOTS.md, REPOSITORY.md, UPDATES.md (0dca498c), TRUST.md (draft 5) and TRANSACTIONS.md use these key names and paths. Values keep their hyphens (`auto-safe`, `merge-auto`, `hash-only`).

**Repo file `/etc/ax/repos.d/<name>.conf`**: same syntax as `ax.conf`, every key carries the `repo.` prefix (final L12 ruling, REPOSITORY.md draft 3h 2bd0a630). REPOSITORY.md section 9 owns the meaning.

| Key | Type / values | Default | Defined in |
|---|---|---|---|
| `repo.name` | repo name, matches the file name | required | REPOSITORY.md |
| `repo.enabled` | bool | `true` (`testing.conf` ships `false`) | REPOSITORY.md |
| `repo.channel` | `stable`, `dev` | `defaults.channel` | REPOSITORY.md 8 |
| `repo.priority` | integer, higher wins | shipped core, extra and testing files set `100`; a source that omits it gets `50` (W03, W08); `priority` stays outside `defaults.*` | REPOSITORY.md 7 |
| `repo.mirrors` | comma separated base URLs | required | REPOSITORY.md 10 |
| `repo.mirror_order` | `list`, `random`, `fastest` | `defaults.mirror_order` | REPOSITORY.md 10 |
| `repo.trust` | `strict`, `signed`, `hash-only` | `defaults.trust`; shipped core `strict`, extra and testing `signed` | TRUST.md 4 |
| `repo.keys` | comma separated key ids allowed to sign (required for `strict`) | none | TRUST.md 3 |
| `repo.allow_unsigned` | bool, required for `hash-only` | `defaults.allow_unsigned` | TRUST.md 4 |
| `repo.on_expired` | `warn`, `fail` | `defaults.on_expired` | REPOSITORY.md 6 |

The `defaults.*` namespace is decided: W03 confirmed it (a source file's own keys win over it) and W04 confirmed `defaults.trust = signed` and `defaults.allow_unsigned = false` (TRUST.md draft 5, 86c34107, section 11). `hash-only` is never a default and `strict` needs pinned keys.

### 5.4 Names reserved next to config files

`F.axnew`, `F.axsave`, `F.axorig` (CONFIG-SNAPSHOTS.md 1.3) are the only suffixes ax adds beside a config file. FORMAT.md forbids shipping them in a payload. TRANSACTIONS.md rollback uses the same set and no separate `.ax-old`.

### 5.5 Names fixed here for cross-spec consistency

- Package archive: `.axpkg`, with signatures named by TRUST.md and REPOSITORY.md once they agree on one scheme (open with W03/W04, see 8).
- Hook scripts use the hyphen names of FORMAT.md section 5 (`pre-install`, `post-upgrade`, and so on). Log fields and docs use the same spelling.
- Reserved names: packages named `ax-*` belong to the official repos. Whether a source is official is decided by the signing key's `official: yes` flag (TRUST.md 3), never by the repo name. The one-run override is the command line flag `--allow-reserved-names` (REPOSITORY.md 7, W03 proposal, W04 to confirm); it is never set by config and is logged loudly.
- Trust level names are whatever TRUST.md defines. REPOSITORY.md and LOGGING.md examples copy them.

### 5.6 Command table

One list of user-facing commands, so siblings do not drift. Detailed semantics are in the owning spec.

| Command | Purpose | Spec |
|---|---|---|
| `ax update` | refresh indexes | REPOSITORY.md |
| `ax install`, `ax remove [--purge]`, `ax upgrade [pkg...]` | change packages | TRANSACTIONS.md |
| `ax rollback <txn>` | undo a transaction | TRANSACTIONS.md |
| `ax pin add/remove/list`, `ax hold` (alias of a `hold` pin) | version pins | CONFIG-SNAPSHOTS.md |
| `ax snapshot create/list/show/diff/restore/prune` | recovery snapshots | CONFIG-SNAPSHOTS.md |
| `ax pending`, `ax status` | list not-yet-applied services and reboots | UPDATES.md |
| `ax key import/list/revoke` | keyring | TRUST.md |
| `ax repo add/remove/list` | repositories | REPOSITORY.md |
| `ax log` | read the transaction log | LOGGING.md |
| `ax query`, `ax verify` | read-only inspection | TRANSACTIONS.md |

Command names are proposals gathered from the drafts. They are not frozen.

## 6. Design principles

- Plain files over opaque databases. Every state file is readable with `cat` and `rg`.
- The user decides. No silent actions, no forced updates, no forced reboots, no hidden telemetry.
- Verify before touching the system. Fail closed on signature errors for trusted repos; the owner can still change the policy.
- No artificially restricted administration: any package, including official ones, can be removed by an administrator.
- Reproducible and auditable: every transaction is logged with enough detail to explain what changed.
- Small core, tools that compose. Each tool does one job and has a testable interface.

## 7. Non-goals (draft 1)

- Not a build system. Source packages (recipes) are a later extension.
- Not a service manager or init. ax asks the init system to restart services and does not implement it.
- No Linux package format compatibility (deb, rpm, pacman) in draft 1. A converter may come later.
- No mandatory online account, activation or central authority.
- No live kernel patching in draft 1.
- No GUI in draft 1. A front end can sit on top of the same library later.
- No automatic upgrades by default.

## 8. Open questions

Closed:

1. ~~Archive container~~ Decided in FORMAT.md: tar compressed with xz, members `AXINFO`, `AXFILES`, `AXCONFIG`, `scripts/`, `data/`.
2. ~~Signature scheme~~ Decided in TRUST.md: Ed25519 signatures, verified in the prototype with the host `openssl`.
3. ~~One tree or separate channels~~ Decided in REPOSITORY.md section 8: `stable` and `dev` are separate trees.
11. ~~Snapshot design and retention~~ Decided in CONFIG-SNAPSHOTS.md 3.3 and 3.5 with TRANSACTIONS.md "Snapshots" and LOGGING.md (W06 confirmed): the snapshot holds the manifest, `pins.conf`, `etc-ax/` and `config/`; package payload is referenced by name, version and hash in the package cache; `undo/` holds hardlinks of replaced or removed non-config files for fast offline crash rollback, with the cache as fallback. Retention is the union of the newest `snapshots.keep` (10) and the last `snapshots.keep_days` (30); manual snapshots and those of failed or unfinished transactions are never auto-pruned.
4. ~~Release in file name~~ Decided in FORMAT.md (W02 b1119ffb, agreed with L12): revision is inside `Version`, no `Release` field, file name `<name>-<version>-<arch>.axpkg`, never parsed. REPOSITORY.md conforms.
5. ~~Index field names and dependency syntax~~ Decided in FORMAT.md: the index copies AXINFO names (`Summary`, `BuildDate`, `InstalledSize`); dependencies are `name >= ver` with `<<` and `>>`, no parentheses.
8. ~~Config declaration~~ Decided in FORMAT.md: the `AXCONFIG` member is canonical, with `noreplace` and `managed` flags. CONFIG-SNAPSHOTS.md conforms.
9. ~~Restart metadata~~ Decided in FORMAT.md: only `Services` and `Requires-Reboot`; the restart policy is owner config (`updates.*`).
14. Multi-architecture: W02 ruling in FORMAT.md 2.6: one `Arch` value per archive (`x86_64`, `aarch64`, `i686`, `any`); multiarch is out of format 1. Not yet confirmed by W03, L12. (W03, L12)
10. ~~Pin operators~~ Decided in FORMAT.md 2.3 and 2.7, confirmed by W06 (CONFIG-SNAPSHOTS.md 2.2, 41238320): pins use exactly the five dependency operators `<<`, `<=`, `=`, `>=`, `>>`; a bare `<` or `>` is `E_CONFIG` naming the line; commas AND the comparisons.

Resolver spec: W08 now writes docs/ax/RESOLVER.md (priorities, pins as hard constraints, `Provides`, alternatives). The resolver is no longer described in this file.

Closed by the latest heads (read-only check of REPOSITORY.md 3g):

6. ~~Signature file names and trust level names~~ Decided in REPOSITORY.md: `INDEX.sig`, `INDEX.meta.sig`, `REVOKED.sig`, `<archive>.axpkg.sig`; trust levels `strict`, `signed`, `hash-only`. W04 aligns the `.ax.sig`/`index.sig` examples in TRUST.md 2.
7. ~~Where `Serial`/`Expires` and the revocation list live~~ Decided in REPOSITORY.md 6 and 6a: `Serial` and `Expires` are in `INDEX.meta`; `REVOKED` and `REVOKED.sig` sit beside `INDEX` (format in TRUST.md 6).
17. ~~Does the local database record the source repo~~ Decided here (section 5.2): `db/` records repo and channel per package, so repo-level pins work. W05 and W06 carry it in TRANSACTIONS.md and CONFIG-SNAPSHOTS.md.

Still open, each with an owner or marked out of scope for T012:

12. How does ax learn which services use a replaced library? Owner: W07, answer in UPDATES.md 4.1 (running processes holding replaced files, plus the AXINFO `Services` list). If UPDATES.md does not settle it by the end of T012, it is recorded there as a limitation.
13. Source packages and a recipe format. Out of scope for T012 (non-goal in section 7). Owner later: L12, as a separate task.
15. Edition switching (docs/TARGET.md): metapackages or another mechanism. Out of scope for T012. Owner later: L12, after the package format is stable.
16. A native signature verifier on Axiovarn; the prototype uses the host `openssl`. Out of scope for T012 (host-side prototype only). Owner later: W04's TRUST.md section 1 TODO, to be a separate task.

Questions 4 to 17 came from the W15 review (agents/L12-W15/REPORT-1.md). Anything beyond the numbered list is not tracked here.
