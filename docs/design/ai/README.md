<!-- SPDX-License-Identifier: MIT -->
# AI subsystem design (T028)

Status: DESIGN ONLY, awaiting Archie's approval. No code exists, nothing was built, run or measured. Written by L13 and L13-W01 to W15. Labels in each file: DECIDED (JJ or docs), PROPOSED, UNVERIFIED.

## Sections
01 overview, 02 toggle, 03 modes, 04 autonomous permissions, 05 privacy, 06 inference service, 07 OS independence, 08 /ai filesystem (owns the canonical layout), 09 models, 10 threat model, 11 audit and rollback, 12 user controls, 13 kernel surface, 14 verification and phasing, 15 review (round 1) and 15-review-round2 (re-check, all earlier conflicts resolved).

## Design in brief (PROPOSED unless marked)
- DECIDED: AI is a fundamental, fully toggleable subsystem. Modes: disabled, assistant, integrated, autonomous. Disabling impairs no ordinary OS function. Inference is not in the kernel. Telemetry level 0 by default. Recovery and shutdown are human-only.
- Mode: ceiling in `/etc/ai/mode`; effective mode = min(cmdline `ai=<mode>`, ceiling, user, session, app or agent), lowering only. `/ai/mode` is the read-only effective value written by `aimoded`. Default ceiling is `disabled` everywhere.
- Kill path (`/ai/control/stop`, `aictl stop`, generic secure-attention key): disabled, revoke grants, kill agent trees, immediately. Ordinary lowering is graceful.
- Autonomous: agent is an unprivileged principal, default-deny grants with mandatory expiry (1 h default, 30 d max), tiers T0 to T3, hard limits with no approval path. Reboot, expiry, failure and rollback cap autonomous at integrated.
- Components: `aimoded` (mode and kill), `aid` (inference supervisor), `ai-broker` (policy, grants, consent prompts), `ai-audit`. Control tool `aictl`. The kernel has no AI feature (13).
- Core never depends on AI (07 R1 to R8), with one listed exception: init evaluating a start condition on `/etc/ai/mode`.

## Needs JJ or Atlas (not decided by L13; recommendations in DECISIONS-NEEDED.md)
1. Remote inference: allowed at all, and default (proposed: allowed, off, per-endpoint opt-in).
2. Admin lock of a user at disabled on shared machines.
3. May root read a user's AI memory (proposed: yes, explicit audited command only).
4. Meaning of telemetry levels 4 to 9.
5. Owner override of the fixed AI deny on recovery, shutdown and rollback.
6. May the AI edition preselect the AI package group, and default to assistant.
7. Non-removable AI-active indicator vs "everything is customizable".
8. Model weight licensing and hosting use-restricted models.
9. Stub backend vs named reference model as the first gate.
10. Whether autonomous ships in 1.0.

## Missing tasks (none exist in TODO.md)
Capability model (G5 and G6 in 14 are BLOCKED without it), IOMMU, Unix sockets with peer credentials, file-change notification, trusted input path / secure-attention key, snapshot service with path restore and label API. Also T012 (model package format, key format) and L07 (`/ai` as plain files or `/run/ai`).

## Evidence
All content is design. Test plans in 14 list host tests vs QEMU-with-serial-log, none run.
