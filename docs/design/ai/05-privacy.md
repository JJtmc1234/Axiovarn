<!-- SPDX-License-Identifier: MIT -->
# AI subsystem 05: privacy (T028, L13-W05)

Design only. Labels: DECIDED (from JJ or docs), PROPOSED (mine), UNVERIFIED (needs checking).

## Fixed inputs
- DECIDED: telemetry is opt in, has ten levels 0 to 9, default 0 (none). No mandatory telemetry, accounts or forced AI (PHILOSOPHY.md, DECISIONS.md).
- DECIDED: AI modes are disabled, assistant, integrated, autonomous. Disabling never impairs ordinary OS functions. Inference need not be in the kernel. Recovery and shutdown are outside any AI's authority.
- DECIDED: AI state is exposed as files under /ai. Layout per 08 (A5): per-user data is `~/.ai/{config,memory,context}`, policy in `/etc/ai/`.

## 1. Telemetry levels
Telemetry is about the OS reporting to the outside. AI prompts, context and memory are never telemetry payload at any level (see section 3).
- PROPOSED level definitions (exact wording of 1 to 9 is an open question):
  - 0 none, nothing leaves the machine. Default. No network call is made for telemetry.
  - 1 install ping: one anonymous "a boot happened" counter per release, no identifiers.
  - 2 crash signatures: stack hash and module name only.
  - 3 crash reports: backtrace and kernel log excerpt, user previews before send.
  - 4 to 9 are reserved for coarser to richer hardware, performance and usage statistics. Each is defined in a public table before it can ship. Nothing at any level may include file names, file contents, prompts, model outputs, or AI memory.
- PROPOSED (A6): the level is an OS setting, a root-owned file `/etc/telemetry/level`, not under `/ai`, so deleting `/ai` cannot change it. A per-user lower cap is allowed. The effective level is the minimum of the two. Raising it needs an explicit user action, never a package update or AI action. There is no separate "AI telemetry" switch.
- PROPOSED: every outgoing record is written first to a local outbox the user can read, with a send log. Level 3 and above shows a preview.
- Rejected: a default of 1 "to count installs" (violates the default of 0). Rejected: tying telemetry level to AI mode, since they are independent.

## 2. What AI may read
- PROPOSED: deny by default. An AI component has an identity (like a service account) and holds capabilities granting read on named scopes. No scope means no access, in every mode.
- PROPOSED scopes, granted per component and per user: the user's explicit selection (a file the user passes in), the current app's own data, `~/.ai/context/` (context the user has chosen to keep), system logs (redacted), hardware and config files (read only), and the user's home as a whole. The home scope is never granted implicitly in assistant mode. Always off limits unless the user grants it by name: credentials, keyrings, SSH and GPG keys, browser profiles, other users' homes, and password and token files.
- PROPOSED: write and action authority is a separate grant from read. Integrated and autonomous modes raise what can be granted, not what is granted by default. Granting is always by a human.
- PROPOSED: every read by an AI component is logged to the structured JSONL log (who, scope, path, time, size) with no file contents. The user can inspect it with ordinary tools.
- Rejected: a single "AI can see everything the user can see" switch.

## 3. Local only by default
- PROPOSED: the default inference path is local on the same machine, and an AI component has no network capability unless one is granted. Disabled mode loads no model and opens no AI sockets. This must not break any OS function (DECIDED).
- PROPOSED: local model files and indexes live in `/ai`, per-user memory and context in `~/.ai`, all under the user's control and are included in ordinary backups only if the user chooses.

## 4. Cloud and remote models (opt in)
- PROPOSED rules:
  1. Off until the user adds a named endpoint. No built in default provider, no pre-filled keys, no account required.
  2. Per endpoint, the user picks the scopes that may be sent. The default is the current prompt only, not files or memory.
  3. First use of each scope on each endpoint prompts with a preview of exactly what will leave. Standing approvals are revocable and listed.
  4. Data sent is logged locally (endpoint, scope, byte count, time) with no content by default. An optional full outbox is available for audit.
  5. Fail closed: if the endpoint is unreachable, the component falls back to local or does nothing. It never retries via another endpoint.
  6. Secrets and the always off limits items from section 2 are filtered before sending and cannot be unlocked for remote endpoints without a separate explicit step.
- UNVERIFIED: whether reliable automatic secret detection is possible. Treat the filter as a safety net, not a guarantee, and say so in the UI.
- Rejected: silent cloud fallback when the local model is weak.

## 5. Retention and deletion
- PROPOSED: prompts and responses are not kept after the session by default. Persistent memory is a separate opt in feature, per user, stored as plain files in `~/.ai/memory/` that the user can read, edit and delete.
- PROPOSED: a single command and a settings page delete: one conversation, all memory, all caches and indexes, or everything for a component. Deletion is real removal of files and index entries. UNVERIFIED: on SSD and snapshot-backed storage, secure erasure is limited. Per A12, memory is snapshotted but flagged (recovery asks before restoring it), while cache and model weights are excluded. Because snapshots may keep old copies of memory, deleting memory also offers to prune its snapshots, and the limits of secure erasure are documented to the user.
- PROPOSED: each memory item records its source (which app and when). Uninstalling an app offers to delete the AI memory derived from it. Retention limit setting per user, default "session only".
- PROPOSED: crash dumps and logs must not capture prompt text by default.

## 6. Per-app data boundaries
- PROPOSED: apps do not share AI context by default. Each app gets its own context namespace (`~/.ai/context/<app>/`). An AI component reading app A's context does not gain access to app B's.
- PROPOSED: an app declares in its manifest what it exposes to AI, and the user sees and can narrow it. Undeclared data is not exposed. An app cannot read another app's AI-visible data through the AI (no confused deputy): requests are checked by `ai-broker` against the invoking user's capability and the agent's grant, taking the stricter (A9). Consent prompts for sharing or remote sends are rendered by the permission broker, never by the model or `aid` (A8).
- PROPOSED: per-user separation applies in multi-user systems. One user's memory and context are unreadable to another user or to root-run AI helpers acting for someone else. Root can delete but is not given a convenient read path.

## Open questions
1. Exact definitions for telemetry levels 4 to 9, which JJ or Atlas must define (review C4).
2. Should root be able to read a user's AI memory, given administrative access is never artificially restricted (PHILOSOPHY.md)? Tension with section 6. For JJ (review C3).
3. Is a per-endpoint scope model too heavy for the first release?

Round 2: rulings applied A5, A6, A8, A9, A12
