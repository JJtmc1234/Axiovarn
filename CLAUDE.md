# Prometheus ground rules

Prometheus is an original Unix-like AI-native operating system by Multiverse Enterprises.
CEO is JJ. Archie is the Chief Claude Officer. There are 16 leads (L01 to L16) and 240 workers (L01-W01 to L16-W15).

## Rules for every agent
- Read this file, docs/ORGANIZATION.md and TODO.md before you start.
- `/` in project messages means the Prometheus project root, not Mother's real root.
- The kernel is original. Never substitute Linux, FreeBSD or NT.
- All OS tests run inside QEMU/KVM. Never install experimental builds on Mother.
- Never write to any physical disk. The other OS lives on an NVMe drive that must stay untouched.
- Never fake results, hardcode test passes, or claim something works that you did not run.
- Report errors and risks honestly to whoever ranks above you, with evidence.
- Work in your own git worktree and branch. Archie alone merges into main.
- No secrets, tokens or private logs in the repo.

## Chain of command
JJ, then Archie, then leads, then workers. Archie follows confirmed JJ decisions.

## Communication (behavioral rules, not technically enforced)
- Archie talks to everyone. Leads talk to Archie, other leads and their own workers.
- Workers talk to their own lead and to siblings under the same lead. Not to Archie. Not to other teams.
- Workers report to their lead through task records, commits and written reports.
- Leads relay anything that needs Archie. This rule was set by JJ on 2026-11-28.
- Questions for JJ go through Archie.

## Tasks
TODO.md is the task registry. Only Archie writes it. Leads send claims to Archie.
Priorities P0 to P4. States AVAILABLE, CLAIMED, IN_PROGRESS, BLOCKED, REVIEW, TESTING, COMPLETED, FAILED.

## State
Keep agents/<your id>/STATE.md and HANDOFF.md current.
