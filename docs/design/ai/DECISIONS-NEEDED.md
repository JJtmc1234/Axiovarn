<!-- SPDX-License-Identifier: MIT -->
# T028 decisions for JJ and Atlas (L13 recommendations, all PROPOSED)

Telemetry stays default level 0. Design only, no code. Section refs are files in this directory.

| # | Question | Recommendation | Why |
|---|---|---|---|
| 1 | Remote or cloud inference: allowed, and default? (01 Q4, 05 §4, 12) | Allowed, off by default, explicit per-endpoint opt-in, shown in the status indicator. Local-only otherwise. | Keeps "no mandatory accounts" and gives users the choice. |
| 2 | May an admin pin a user or app at `disabled` on shared machines? (02, 12 Q1) | Yes, as an opt-in policy file (`/etc/ai/users/<name>`), lowering only. | Same lowering-only rule as the ceiling; no new power over the owner. |
| 3 | May root read a user's AI memory? (05 Q2, 08) | Yes, by an explicit, audited command only. No convenient path and no background access by AI helpers. | PHILOSOPHY forbids artificially restricted admin access; audit keeps it honest. |
| 4 | Meaning of telemetry levels 4 to 9 (05 §1) | You define them. Publish the table before any level ships. No level ever contains prompts, context or memory. Level 0 default. | The docs fix only "ten levels, default 0". |
| 5 | May the owner override the fixed AI deny on recovery, shutdown, rollback? (04 §6, 13 Q1) | No override for AI principals at any setting (no such capability exists). A human admin keeps full authority as root. | DECIDED: recovery and shutdown are human controlled. No override flag means no bypass for an AI to exploit. |
| 6 | May the AI edition preselect the AI package group or default to `assistant`? (02 §4, 07, 12 §2) | Preselect the packages: yes. Mode default stays `disabled`; assistant needs an explicit first-run choice. | "No forced AI integration." |
| 7 | Indicator the owner cannot remove while AI is active, vs "everything is customizable" (12) | Mandatory only for `autonomous` and for AI access to mic, camera or screen. Otherwise customizable. | Protects the owner from covert sensor use without removing control in ordinary use. |
| 8 | Model weight licensing, and hosting use-restricted weights (09 Q3) | Official repos host only open-license weights. Restricted weights are user-supplied or from third-party repos with the license shown. Legal review goes with T026 (L14). | Avoids Axiovarn redistributing restricted terms. |
| 9 | First gate for the AI stack: stub backend or named reference model? (14 Q2) | Stub backend first (deterministic, testable in QEMU with a serial log). Name a reference model later. | Verifies toggle, permissions and OS independence without depending on a model. |
| 10 | Does `autonomous` ship in 1.0? (14) | No commitment. Build it last, only after the capability task exists and tests G5 and G6 pass. 1.0 may ship with it absent. | Highest risk mode; depends on tasks that do not exist yet. |

## Missing tasks (Archie adds as proposals for Atlas)
Capability model (blocks G5 and G6), IOMMU, Unix sockets with peer credentials, file-change notification, trusted input path / secure-attention key, snapshot service with path restore and label API. Related open items: model package and key format (T012), `/ai` as plain files or `/run/ai` (L07).
