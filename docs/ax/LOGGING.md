<!-- SPDX-License-Identifier: MIT -->
# ax logging: JSONL transaction log

Status: draft 2 (L12-W05), reconciled with TRANSACTIONS.md, CONFIG-SNAPSHOTS.md (3d3f9fdd), UPDATES.md (e89c6095), FORMAT.md (8e8a2810), TRUST.md (49d51078). Schema `v` is still 1: draft 2 only adds events and fields, as the compatibility rule allows. Tool author: W12 (`tools/ax/axlog.py`). Transaction semantics: see TRANSACTIONS.md.

## Principles
- Plain text, one JSON object per line (JSONL, UTF-8, `\n` line ends). Readable with `cat`, `grep`, `jq`.
- Local only. `ax` never sends the log anywhere. No telemetry (docs/PHILOSOPHY.md).
- Append only. `ax` never rewrites or deletes past lines. Rotation is by renaming whole files.
- No secrets. Never log passwords, private keys, auth headers or URL credentials (strip `user:pass@`).

## Location
| Purpose | Path | Override |
|---|---|---|
| System log (root installs) | `/var/log/ax/ax.jsonl` | `log.path` in `/etc/ax/ax.conf` (`key = value` with dotted keys, no sections, per CONFIG-SNAPSHOTS.md) |
| User log (non-root, per-user root) | `$XDG_STATE_HOME/ax/ax.jsonl` (default `~/.local/state/ax/ax.jsonl`) | same |
| Tools and tests | any path passed with `--log FILE` | `AX_LOG` env var |

Paths and keys are fixed by DESIGN.md section 5 (1a7b080b): `/var/log/ax/ax.jsonl` with rotated `.1` to `.8`, keys `log.path`, `log.max_size` (default 16MiB), `log.keep` (default 8).

Directory mode 0755, file mode 0644 (the log is not secret, owner may tighten it).
Rotation: when the file exceeds 16 MiB (`log.max_size`), keep `log.keep` files (default 8), rename to `ax.jsonl.1`, shift older ones, keep 8. A rotation event is written as the first line of the new file (`event: "log.rotate"`). Rotation is never done mid-transaction.

## Line format
Every line is one object. Required fields on every line:

| Field | Type | Meaning |
|---|---|---|
| `v` | int | Log schema version. This document is `1`. |
| `ts` | string | UTC time, RFC 3339 with milliseconds: `2026-11-28T08:15:30.123Z` |
| `seq` | int | Per-file monotonically increasing line counter, starting at 1 (resets on rotation). |
| `event` | string | Event name from the table below. |
| `level` | string | `debug`, `info`, `warn`, `error`. |

Optional on any line: `txn` (transaction id), `pkg` (package name), `ver` (version string as in FORMAT.md), `repo`, `channel` (`stable`/`dev`), `msg` (human readable), `pid`, `user`.

Unknown fields must be ignored by readers. Writers must not remove or retype fields within schema `v` 1. New fields may be added. A breaking change increments `v`.

### Transaction id
`txn` is `YYYYMMDDTHHMMSSZ-<6 hex>` (UTC start time plus random suffix), e.g. `20261128T081530Z-a3f09c`. Unique per transaction, shared by all lines of that transaction and used as the snapshot and journal name (see TRANSACTIONS.md).

### Events
| Event | Level | When | Extra fields |
|---|---|---|---|
| `txn.begin` | info | transaction starts | `op` (`install`/`remove`/`upgrade`/`rollback`/`snapshot`/`prune`), `targets` (list of `name` or `name=ver`), `cmdline` (string, args only), `dry_run` (bool) |
| `txn.plan` | info | plan resolved | `add`, `remove`, `upgrade` (lists of `{pkg, ver, from?}`), `bytes_download`, `bytes_install` |
| `txn.phase` | debug | phase entered | `phase` (see TRANSACTIONS.md: `lock`, `plan`, `download`, `verify`, `snapshot`, `stage`, `commit`, `post`, `unlock`) |
| `txn.commit` | info | all file changes applied | `files` (count) |
| `txn.end` | info/error | transaction finished | `result` (`ok`/`failed`/`rolled_back`/`aborted`), `duration_ms`, `error` (object, optional), `snapshot` (id) and `snapshot_manifest_sha256` (lowercase hex SHA-256 of the final `manifest.json`), both present only when the transaction made a snapshot |
| `pkg.download` | info | archive fetched | `pkg`, `ver`, `repo`, `url` (credentials removed), `bytes`, `sha256` |
| `pkg.verify` | info/error | signature and hash check | `pkg`, `ver`, `ok` (bool), `trust` (`strict`/`signed`/`hash-only`, TRUST.md), `key` (key id/fingerprint), `reason` (on failure) |
| `pkg.install` | info | package files placed | `pkg`, `ver`, `files` (count), `from` (previous version when replacing) |
| `pkg.remove` | info | package files removed | `pkg`, `ver`, `files` (count), `kept` (count of kept config files) |
| `script.run` | info/error | install/remove hook run (phase 1: no chroot, cwd = root) | `pkg`, `ver`, `script` (`pre-install`, `post-install`, `pre-remove`, `post-remove`, `pre-upgrade`, `post-upgrade`, FORMAT.md), `exit` (int, absent on timeout or when it could not be started), `ok` (bool), `duration_ms`, `msg` (tail of output or the error). Level `error` when not `ok` |
| `config.keep` | info/warn | user's config file kept | `pkg`, `path`, `interactive` (bool), `old_pristine`, `new_pristine`, `live` (sha256 values) |
| `config.merge` | info | three-way merge applied | same fields as `config.keep` |
| `config.replace` | warn | owner chose to replace, old saved as `.axsave` | same fields, plus `saved` (path) |
| `config.axnew_written` | warn | new shipped copy stored as `F.axnew` | `pkg`, `path`, `new_copy` |
| `snapshot.create` | info | recovery snapshot made | `snapshot` (id, equal to `txn` for transaction snapshots), `kind` (`auto`/`manual`/`native`), `bytes`, `partial` (bool), `manifest_sha256` (hash of `manifest.json` as first written) |
| `snapshot.skip` | warn | no snapshot made because `snapshots.auto = false` (CONFIG-SNAPSHOTS.md 3.2) | `msg` |
| `snapshot.prune` | info | snapshot removed by retention | `snapshot`, `reason` |
| `snapshot.restore` | info | snapshot restored | `snapshot`, `reason`, `manifest_sha256` (hash computed at restore time), `manifest_ok` (bool: equals the `snapshot_manifest_sha256` recorded in that snapshot's `txn.end`) |
| `service.restart` | info/warn | affected service handled (UPDATES.md 4.2) | `unit`, `action` (`reload`/`restart`/`defer`/`skip`), `result` (`ok`/`failed`/`skipped`/`deferred`), `policy` (`ask`/`auto-safe`/`never`) |
| `pending.set` / `pending.clear` | info | item written to or removed from `/var/lib/ax/pending/` | `kind` (`service`/`session`/`reboot`), `name`, `reason` |
| `rollback.begin` / `rollback.end` | warn / info | rollback started/finished | `reason` (begin), `result` (`ok`/`failed`, end), `error` (end, on failure) |
| `repo.sync` | info/warn/error | index refreshed (client level, once per repository and channel) | `repo`, `channel`, `result`, `bytes`, `warnings` (list of strings, optional) |
| `repo.refresh` | info | local repository index verified and state saved (axlocalrepo) | `serial`, `packages`, `warnings` (count) |
| `repo.fetch` | info | package archive fetched from a local repository and verified | `pkg`, `ver` |
| `repo.fetch.fail` | error | fetch or verification of an archive failed | `pkg`, `ver`, `msg` |
| `pin.set` / `pin.clear` | info | version pin changed | `pkg`, `constraint` |
| `pin.skip` / `pin.override` | info/warn | pinned package skipped in a plan / pin ignored with `--ignore-pin` | `pkg`, `constraint`, `ver` |
| `key.import` | info | key added to keyring (after fingerprint confirmation) | `key` (id), `name`, `role`, `source`, `fingerprint` |
| `key.revoke` | warn | key revoked | `key`, `reason`, `origin` (`local`/`list`) |
| `key.unrevoke` | warn | revocation removed by the owner | `key` |
| `trust.change` | warn | repo trust level changed by the owner | `repo`, `from`, `to` |
| `trust.override` | warn | a per-run override flag was used (TRUST.md 4.1 and section 10; never default, never from config, loud, shown in the plan, always logged) | `repo`, `flag` (`--no-verify` or `--allow-reserved-names`), `reason` (`verification-disabled` or `reserved-prefix`), `level_overridden` (`--no-verify` only), `pkg` (`reserved-prefix` only) |
| `repo.serial_reset` | warn | repo index serial went backwards and the owner accepted it | `repo`, `from`, `to` |
| `repo.add` / `repo.remove` | info/warn | source added to or removed from the config | `repo`, `url` (credentials removed), `channel`, `trust` |
| `repo.mirror_fail` | warn | mirror failed, next one tried (REPOSITORY.md) | `repo`, `url`, `reason` (`connect`/`http`/`size`/`checksum`/`signature`) |
| `test.hook` | warn | a test-only hook is active (`AX_ALLOW_TEST_HOOKS=1`, e.g. `AX_TXN_PAUSE_AT`); never written in normal runs | `where`, `msg` |
| `log.rotate` | info | first line after rotation | `previous` (filename) |
| `log.recover` | warn | writer found a truncated last line | `dropped_bytes` |

Config event names follow CONFIG-SNAPSHOTS.md section 4. The `config.conflict` event of draft 1 is dropped.

### Error object
`{"code": "E_VERIFY", "msg": "signature check failed", "detail": "..."}`.
Codes (stable strings): `E_LOCK`, `E_NETWORK`, `E_VERIFY`, `E_RESOLVE`, `E_DISK`, `E_SCRIPT`, `E_CONFLICT`, `E_PIN` (plan violates a pin, or a pin is unsatisfiable), `E_TRUST` (unknown, untrusted, expired or revoked signer, serial rollback, missing required signature; `E_VERIFY` stays for a bad signature or hash), `E_SNAPSHOT` (required snapshot cannot be made, or restore impossible; reason `manifest-hash` when the manifest hash differs from the logged one), `E_CONFIG` (bad AXCONFIG, ax.conf or pins.conf syntax), `E_ROLLBACK`, `E_INTERNAL`. New codes may be added.

### Resolver errors
`axresolve` raises `ResolveError` with a one-line message and `.code` and `.reason` attributes (RESOLVER.md section 6, implemented in axresolve 60d68208). Mapping to log codes, agreed with W08:
| Resolver failure | Log `error.code` | `error.reason` |
|---|---|---|
| nothing provides the atom, no version matches, wrong channel | `E_RESOLVE` | `unsat` |
| two packages cannot coexist (Conflicts, or two versions of one name) | `E_RESOLVE` | `conflict` |
| excluded by a pin, or conflicts with a pinned package | `E_PIN` | `pin` |
| malformed pin line or atom (axmeta error, CLI exit 2) | `E_CONFIG` | `syntax` |
`E_CONFLICT` is not used by the resolver. It means a file path owned by another installed package, found in the stage phase (TRANSACTIONS.md). There is no `E_UNSAT` and no `E_DEPCONFLICT`. The error object has an optional `reason` string next to `code`, `msg` and `detail`; readers must ignore unknown reasons.

### Example
```
{"v":1,"ts":"2026-11-28T08:15:30.123Z","seq":1,"event":"txn.begin","level":"info","txn":"20261128T081530Z-a3f09c","op":"upgrade","targets":["openssl"],"cmdline":"ax upgrade openssl","dry_run":false,"user":"root"}
{"v":1,"ts":"2026-11-28T08:15:31.400Z","seq":2,"event":"pkg.verify","level":"info","txn":"20261128T081530Z-a3f09c","pkg":"openssl","ver":"3.4.0-2","ok":true,"trust":"strict","key":"AX-CORE-2026"}
{"v":1,"ts":"2026-11-28T08:15:33.002Z","seq":3,"event":"txn.end","level":"info","txn":"20261128T081530Z-a3f09c","result":"ok","duration_ms":2879}
```

## Writer rules
1. Open with `O_APPEND`; write each line with a single `write()` call (line under 4 KiB, truncate `msg`/`detail` with `"..."` if needed) so concurrent lines never interleave.
2. `fsync` after `txn.begin`, `txn.commit` and `txn.end`. Other lines may be buffered.
3. `ts` is generated by the writer, in UTC. Never local time.
4. A transaction that crashes leaves a `txn.begin` with no `txn.end`. On next start `ax` finds this (see TRANSACTIONS.md, crash recovery), writes its own `txn.end` with `result":"aborted"` or `"rolled_back"`, and continues.
5. If the log cannot be written (disk full, read-only), `ax` warns on stderr. For mutating operations it refuses to proceed unless `--no-log` is given explicitly. The refusal is not silent.
6. A reader must tolerate a truncated final line (skip it) and unknown events.

## Reader / query expectations (for `axlog.py`)
- Iterate lines, skipping blank or invalid JSON lines with a count of skipped lines.
- Filter by `txn`, `pkg`, `event`, `level`, time range.
- `ax log` prints the newest transactions first as a summary: time, op, targets, result.
- Output may be raw JSONL (`--json`) so other tools can parse it.

## Validation checklist (for tests, W14)
- When `txn.end` has `snapshot_manifest_sha256`, it is 64 lowercase hex characters and `snapshot` is also present.
- Every line parses as JSON object with `v`, `ts`, `seq`, `event`, `level`.
- `ts` matches the RFC 3339 UTC millisecond form; `seq` strictly increasing within a file.
- Every `txn.begin` has a matching `txn.end` unless the log is from a crash fixture.
- No line contains `user:pass@` style credentials, with or without a scheme (`https://user:pass@host/x` and bare `user:pass@host/x` are both scrubbed by the writer and flagged by validation).

## Phase 1 implementation (tools/ax/axtxn.py)
`axtxn` writes the events above, including `script.run`, `snapshot.skip` and (tests only) `test.hook`. Not implemented in phase 1, so never logged yet: snapshot retention and pruning (`snapshot.prune`), the 1 GiB free-space guard, `snapshots.required`, `ax snapshot create` and `restore` commands (`snapshot.restore` is only written by an automatic rollback, with `reason` `rollback`), service restarts (`service.restart`, `pending.*`), and interactive config merge (`config.merge`). Validators accept unknown events, so these gaps are not errors.

## Open questions
- Config style (ruled by L12): `/etc/ax/ax.conf` is `key = value` with dotted keys and no sections: `log.path`, `log.max_size`, `log.keep`. W01's master schema records it.
- Whether the system log should be split per day instead of size-based rotation.
- Whether `/var/log/ax` should move to a future structured journal. The JSONL stays as the compatibility format. (Relates to T011 kernel log, separate format.)
