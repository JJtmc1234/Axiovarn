<!-- SPDX-License-Identifier: MIT -->
# AI subsystem 09: model management

Section 09 of T028 by L13-W09. Design only. Labels: DECIDED (JJ/docs), PROPOSED (this doc), UNVERIFIED (needs checking).

## Fixed constraints
- DECIDED: modes are disabled/assistant/integrated/autonomous. Disabling AI never impairs ordinary OS functions. Inference need not be in the kernel. Telemetry is opt in, level 0 default. Recovery and shutdown are outside any AI's authority (ARCHITECTURE.md, PHILOSOPHY.md).
- DECIDED: no forced updates, no mandatory online accounts, no silently overwritten configs, no unnecessary proprietary dependencies.
- DECIDED: AI state lives under `/ai` and is exposed as files. Layout follows 08 (L13 ruling A5); names follow rulings A2/A9: `aictl` is the AI control tool; `aimoded`, `aid`, `ai-broker`, `ai-audit` are the daemons.
- `ax` is the package manager only, so `ax model` and `ax key` stay here as package operations. UNVERIFIED: ARCHITECTURE.md calls the package manager `ppm` ("to be renamed"); this doc follows any later rename.

## 1. What a model is
- PROPOSED: a model is a package of kind `model`, handled by the normal package manager, not a separate downloader. A model package is data only: weights, tokenizer, a metadata manifest. It carries no executable code and no install scripts.
- PROPOSED: layout `/ai/models/<name>/<version>/` (read only after install) with `manifest.toml`, weight files, `LICENSE`, and `PROVENANCE`. `/ai/models/active/<role>` are symlinks selecting the model used per role (chat, embedding, speech, vision), and `/ai/models/local/` holds user supplied models (section 6). Users switch by repointing a link (`aictl` or by hand). `aid` (06) loads models from here; backend workers get read-only access to the model directory. This is the canonical path set of 08.
- PROPOSED: installing a model is a package operation and needs no AI mode. In `disabled` mode (no AI process runs, 14 G1) models stay installable as plain data but nothing loads them. No core package depends on a model (07 R1 to R3).
- Rejected: models bundled into the base OS image as mandatory. Violates "AI never required" and bloats ISO. A small optional default may be offered by the installer, off by default.

## 2. Packaging via `ax`
- PROPOSED: separate channel `models` beside stable and dev. Repos are plain static file trees (HTTP, local dir, USB) so mirrors and offline sneakernet work. No account needed.
- PROPOSED: weights are split into content addressed chunks (SHA-256) so interrupted downloads resume and identical files dedupe across versions and quantizations.
- PROPOSED: `ax` transactions apply to models like any package and are logged in the structured JSONL log. Snapshots (08, A12): manifests, `active/` links and `local/` manifests are snapshotted; weight files are excluded (large, re-downloadable). A rollback restores `active/` links as config, and mode and grants follow the post-rollback rule of A12, so rollback never grants anything by itself.
- PROPOSED: `ax remove ai` removes model packages with the rest of the AI group and offers deletion of `/ai/models` (07, D5).
- UNVERIFIED: whether Decision 79 (independent package repository authority) lets third parties run model repos. This section assumes yes, with user-visible trust per repo. Open for L13/Archie.

## 3. Provenance and verification
- PROPOSED: every manifest records: upstream source URL, upstream revision, SHA-256 of every file, base model and conversion/quantization steps with tool versions, license id, and who packaged it.
- PROPOSED: two signatures are distinct. (a) Repo signature: the repo vouches that the package is what it published. (b) Optional upstream or packager signature over the manifest hash. `ax` verifies (a) always and (b) when present, and shows which of the two the user trusts. When an AI agent triggers an install of an unsigned or unverified model, the confirmation prompt comes from the permission broker (A8), never from the model or `aid`.
- PROPOSED: verify hashes at install and again when `aid` loads a model into a backend worker (cheap check against manifest, full rehash on demand via `ax verify`). A mismatch refuses to load and logs the event. No auto-delete.
- PROPOSED: signing keys are user manageable (`ax key add/remove`); no hardcoded sole authority. Exact key format is deferred to the package manager design (T012).
- PROPOSED: a model with no valid signature can still be installed after an explicit prompt naming the risk (same flow as user-supplied models, section 6).
- Non-goal, stated honestly: hashes and signatures prove origin and integrity, not that a model is safe or unbiased. Weight files can hide backdoors that no check detects. UNVERIFIED: whether weight formats chosen below can be loaded without arbitrary code execution; PROPOSED rule is to refuse pickle-style formats entirely.

## 4. Licenses
- PROPOSED: the manifest carries an SPDX id where one exists, else a custom license tag plus the full text. `ax` shows the license and requires acceptance before first install of any license that is not an OSI-approved or CC0/CC-BY style one. Acceptance is local, stored in `/ai/models/<name>/ACCEPTED`, and never sent anywhere.
- PROPOSED: license classes shown to the user: permissive (e.g. Apache-2.0, MIT), open-weight with use restrictions (acceptable use policies, user-count or field-of-use limits, naming rules), non-commercial, and no license / unknown.
- PROPOSED, pending JJ (15 C8): Axiovarn repos default to hosting classes 1 and 2 only. Non-commercial and use-restricted models are listed with a visible warning, or only as pointers to upstream. Whether Axiovarn may host use-restricted weights at all is JJ's call.
- DECIDED context: Axiovarn is GPLv3 kernel, LGPLv3 libraries, MIT tools (provisional). PROPOSED: model weights are data, not linked code, so they are not subject to those licenses and do not change the license of the OS. UNVERIFIED and legal question: whether weights are copyrightable or whether use restrictions bind downstream; needs counsel before 1.0, and stays an open question for JJ, relayed via L13 and Archie (15 C8). Not decided here.
- PROPOSED: the OS never enforces a license technically (no DRM, no kill switch). It informs; the owner decides.
- Rejected: restricting to "truly open source" (OSI) models only. Too few capable models qualify, and PHILOSOPHY.md favors owner choice over gatekeeping.

## 5. Storage and quantization formats
- PROPOSED: accepted weight formats are exactly GGUF (primary: single file, metadata inside, memory mappable) and safetensors (no code execution by design). Reject pickle/`.pt`/`.bin` containers. This matches 06: each backend declares supported formats in its manifest in `/ai/backends/<name>/`, and `aid` loads a model only if an installed backend declares its format.
- PROPOSED: the manifest names the quantization (e.g. Q4, Q8, F16) and lists variants as separate packages of one model, so users pick size vs quality for their RAM/VRAM. `ax` can recommend a variant from detected memory but never picks silently.
- PROPOSED: `/ai/models` lives on a configurable volume (large files, often a secondary disk), excluded from automatic system snapshots (weights are re-downloadable and huge), but the manifest and active links are snapshotted.
- PROPOSED: files are mmap friendly and aligned so the page cache serves them; this needs no kernel changes.
- UNVERIFIED: GGUF/safetensors spec stability and suitability as of 0.x; the list stays aligned with 06 and is revisited with it. No benchmarks are claimed here.
- Rejected: an Axiovarn specific weight format. No benefit now, large ecosystem cost. Original converters can come later.

## 6. User supplied models
- PROPOSED: `ax model add <path|url>` registers any file the user has. It computes hashes, writes a manifest marked `origin=user`, and shows "unverified, unsigned". Nothing prevents use. Users can write the manifest by hand.
- PROPOSED: fine tunes, LoRA adapters and merges are first class: manifest field `base=` links to the parent. Adapters load on a verified base.
- PROPOSED: user models live in `/ai/models/local/` and are never touched by `ax` upgrades or garbage collection unless the user removes them.

## 7. Updates without forced changes
- PROPOSED: models are never auto updated, replaced or removed. Update checks are off by default; if the owner enables them `ax` only reports. A check is a plain repo index fetch with no identifying data. It is not telemetry: the OS telemetry level (`/etc/telemetry/level`, default 0) is separate and nothing here depends on it.
- PROPOSED: versions install side by side. Old versions stay until the user removes them. `active/<role>` links never change on their own, so behavior does not shift under the user. Rollback is a link switch.
- PROPOSED: if a model is withdrawn upstream or a security issue is found, `ax` shows an advisory but does not delete or disable anything. Only the owner can.
- DECIDED rule applied: config files that conflict (e.g. per model runtime options) follow the interactive merge rule from PHILOSOPHY.md.
- PROPOSED (per 04): in every mode including `autonomous`, an agent may not install, switch (`active/` links), update or remove models, nor change keys, repo trust or license acceptance, without owner confirmation. Confirmation is a per-action prompt from the permission broker (A8), never a standing grant; the `pkg.install` scope of 04 does not cover model or trust changes. Model files are never writable by an agent, `aid` or workers. `aictl` is the owner's tool for switching `active/` links.

## Open questions
1. Package manager final name (`ax` vs `ppm`) and signature key format: T012 [L13].
2. Decision 79: who may operate model repos and what is the default trust root? [L13/Archie]
3. Legal: copyrightability of weights, redistribution of use-restricted weights, license text acceptance. [JJ, via L13 and Archie; 15 C8]
4. Default volume and quota for `/ai/models` (08) [L13].
5. Should the installer offer an optional small default model, and from which license class? [JJ for the default; 06 Q4]

Round 2: rulings applied A2, A5, A6, A8, A9, A12, D5, D9
