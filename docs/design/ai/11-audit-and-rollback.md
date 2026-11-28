<!-- SPDX-License-Identifier: MIT -->
# AI subsystem 11: audit and rollback

Author: L13-W11 for T028. Design only. Labels: DECIDED (JJ/docs), PROPOSED (mine), UNVERIFIED.

## Fixed inputs
- DECIDED: modes disabled/assistant/integrated/autonomous; disabling never impairs ordinary OS functions; inference need not be in the kernel; telemetry level 0 by default (PHILOSOPHY, Q65).
- DECIDED: logging is structured JSONL with dmesg/journalctl/cat/grep/less friendly views; the system has automatic snapshots and recovery; AI state is exposed as files under /ai; human-controlled recovery and shutdown are outside any AI's authority (ARCHITECTURE).
- DECIDED: no silently overwritten config (PHILOSOPHY); this applies to AI edits too.
- UNVERIFIED: the exact kernel/system log schema and the recovery snapshot design are not written yet. This doc states what it needs from them (see Interfaces).

## 1. What is audited
PROPOSED: every AI-initiated action that is not a pure read of data the user already pointed it at. One record per action, written *before* the action runs (intent) and a second record after (outcome), linked by `action_id`. A missing outcome record means the action crashed or was interrupted, which is itself visible evidence.
Audited: file writes/deletes/renames, package operations, service start/stop, config changes, process spawn, network connections, capability grants or denials, mode changes, prompt-approved and prompt-denied requests, and snapshot create/rollback.
Not audited by default: model token streams and prompt text (privacy; see Open questions). Only a hash and length of the prompt are recorded unless the user raises verbosity.

## 2. Record format
PROPOSED: JSONL, one object per line, UTF-8, append only, same envelope as the system log so `grep`/`journalctl` tooling works unchanged. Fields:
`ts` (RFC 3339 + monotonic ns), `seq` (per-stream counter, gap = tampering or loss), `src` ("ai"), `mode`, `agent` (agent/model id, never a person's name), `uid` (the human on whose behalf), `action_id`, `phase` (intent|outcome), `op`, `target`, `cap` (capability used), `decision` (auto|user-approved|user-denied|policy-denied), `result`, `snapshot` (snapshot id if one was taken), `prev_hash`, `hash`.
Alternative rejected: free-text lines in the general log. Not machine verifiable and cannot be filtered by action_id.
Location: DECIDED path family /ai (AI state as files); PROPOSED `/ai/state/audit/YYYY-MM-DD.jsonl` (layout owned by 08), rotated daily, plus a copy of the records into the system log stream at level INFO so one view shows everything. Audit data is never rolled back (08).

## 3. Tamper resistance
PROPOSED threat model: the AI agent (or a compromised model/tool) must not be able to alter or hide its own history. The user as root remains able to do anything (PHILOSOPHY: no artificially restricted admin access), so the goal is tamper *evidence* against the AI, not against the owner.
- The audit writer, `ai-audit`, is a separate small service running as its own uid. AI processes (`aid`, agents) get only an append-only IPC channel to it, via `ai-broker`, with no file capability on /ai/state/audit. The directory is readable by the user, writable only by the writer.
- Hash chain: `hash = H(prev_hash || canonical record)`. Rotation writes a checkpoint record that carries the last hash of the previous file. Truncation, edits or reordering break the chain or the `seq`.
- Periodic anchor: the chain head is also written into the system log and into each snapshot, so rewriting needs both to be forged.
- Optional, off by default: sign checkpoints with a user-held key, or ship the head to another machine the user names. Never to a vendor (telemetry level 0).
- `ai-audit` is not started in `disabled` (no AI process runs, per 02, 07, 14 G1). The mode change itself is logged by `aimoded` (non-AI, always running) into the T011 system log, so the mode history survives without an AI process. `ai-audit` never blocks boot.
Alternatives rejected: full write-once media (breaks "owner controls the machine"); making the kernel refuse root edits (violates PHILOSOPHY); blockchain-style external anchoring by default (network dependency, telemetry).
Fail-closed rule, PROPOSED: if the audit writer is unavailable (disk full, service down), actions that modify state are refused for the AI; reads and the rest of the OS continue. This never affects non-AI operation.

## 4. User-visible history
PROPOSED: `aictl history` (CLI) and a desktop panel, both just views over the JSONL, so nothing exists that is not also a file. Filters: time, action_id, target path, decision, undone/not. Output shows intent/outcome pairs as one line, with the diff or a pointer to it for file changes and an "Undo" handle when a snapshot exists. `aictl verify` recomputes the chain and reports the first break. History is retained until the user prunes it; default size cap with a warning, never silent deletion of audit data.

## 5. Snapshot and rollback of AI changes
PROPOSED: before the first state-changing action of a *task* (one user request), `ai-broker` asks the snapshot service for a labelled snapshot (`ai:<action_id>`), and the audit record stores its id. Granularity is per task, not per file write, to keep snapshot counts sane; destructive single ops (delete, package removal, config overwrite) force their own snapshot.
- Rollback is a user action. `aictl undo <action_id|task>` restores the files and config touched by that task, not the whole system, when the filesystem can do path-level restore (Btrfs subvolume/reflink; UNVERIFIED for PromFS and ext4, which may need a copy-based fallback: a pre-image store for touched files).
- Rollback itself is audited, creates its own pre-rollback snapshot (so undo is undoable), and warns about changes made by the user after the AI task to the same paths; conflicts are shown, user's later edits are kept unless the user chooses otherwise (no silent overwrite).
- Rollback of external side effects (network sends, deleted remote data, started hardware actions) is impossible; such actions are marked `reversible:false` in the record, and in assistant mode require approval each time. DECIDED direction only: autonomous mode scope is set elsewhere (sibling sections).
- Tie to recovery (A12, D7): the snapshot service is core and AI is only a client of its label API. DECIDED: recovery is human-controlled and outside AI authority, so the AI can *create* labelled snapshots but cannot delete, prune, roll back, or alter retention of any snapshot, and cannot touch the recovery boot entry. If the label API fails, the AI action is refused; the snapshot service is unaffected. Pruning of ai-labelled snapshots is by user policy only. Rollback never waits on `aimoded` or any AI process.
- After any rollback, treat it like a boot (A12): effective mode = min(restored ceiling, pre-rollback effective mode), `autonomous` capped at `integrated`, all grants suspended until a human re-confirms via the permission broker. A rollback therefore cannot silently raise `disabled` or resurrect revoked grants.
- D4: the recovery environment may show the audit log ("what the AI changed") only as an optional, failure-tolerant plain-file viewer. Recovery must work unchanged if `/ai` is missing, corrupt or unmounted; nothing under `/ai` is needed to recover.
Alternatives rejected: snapshot per file write (storage churn); AI-driven automatic rollback on failure (puts rollback authority with the AI); relying on package manager undo only (does not cover config/user files).

## Interfaces needed from siblings
- 04/10/13 (permissions, threat model, kernel surface): audited `cap` names and a deny-by-default rule for /ai/state/audit and snapshot-management capabilities.
- 02/03 (toggle, modes): `aimoded` logs mode changes to the T011 system log; `ai-audit` is not started in `disabled`.
- Snapshot service owner (core, outside T028): API for create/label/list by label, path-level restore, and retention exempting labelled snapshots from AI control. UNVERIFIED that it exists.
- T011 (JSONL log): shared envelope fields and hash/seq support; 13 says the audit schema should reuse T011.

## Open questions
1. Is prompt/response content ever logged, and who decides (per-user setting, default hash only)?
2. Which filesystems get path-level restore in 0.x; is a pre-image store acceptable as fallback?
3. Default audit retention and size cap.
4. Is the optional signing/remote anchor worth the key-management burden in v1?
5. Should fail-closed also apply when the AI is a user-started assistant in read-only use?
(1, 3, 4, 5 are listed as L13-level open items in 15-review E12; none is decided here.)

Round 2: rulings applied A2, A5, A12, D4, D7, D8
