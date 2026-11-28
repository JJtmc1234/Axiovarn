# Decisions

## Confirmed by JJ
- 2026-11-28 Project renamed from Prometheus to Axiovarn. Trademark clearance pending. History, worktrees and sessions preserved.
- 2026-11-28 Workforce is Archie plus 8 leads (L01 to L08) plus 120 workers (15 per lead), 129 sessions. The earlier 256 agent plan overloaded Mother.
- 2026-11-28 Atlas (ChatGPT) is Chief Planning Officer. Parallel to Archie. Atlas proposes, JJ approves, Archie executes. JJ is the message bridge.
- 2026-11-28 Workers talk to their lead and siblings, not to Archie.
- 2026-11-28 Agent terminals use a Foot server. The progress-bar plugin is disabled in agent sessions because its lsof scans made load reach about 3000 at 100+ sessions.
- 2026-11-28 Axiovarn aims to be a consumer-ready general purpose OS. Release gates 0.0.1 to 1.0 are in ROADMAP.md.
- 2026-11-28 Principles in PHILOSOPHY.md. Telemetry has ten opt in levels, 0 to 9, default 0.
- Architecture in ARCHITECTURE.md. Licensing is provisional: kernel GPLv3, libraries LGPLv3, tools MIT.
- Mother is a dev host. All OS tests run in QEMU/KVM.

## Open (in QUESTIONS.md)
- 65 System level AI integration architecture.
- 79 Independent package repository authority.
- 91 Live updates, service restarts and reboot strategy.

## Significant engineering assignments
Recorded here by Archie as they are made.

- 2026-11-28 Claim draw 1, seed 1795888997 (details in agents/draw-1.json). Per task, one random pick among the claiming leads who had not yet won. Won: T001 L06, T002 L02, T003 L01, T004 L08. The four leads who lost took P1 tasks by a second draw, honoring stated interest: T006 L04, T007 L03, T009 L07, T010 L05. T005 and T008 stay AVAILABLE.
