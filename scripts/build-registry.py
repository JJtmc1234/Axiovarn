#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Write agents/SESSIONS.tsv: agent id, newest Claude session id, worktree, workspace.
Scope is 16 leads plus workers W01 to W15 (256 sessions)."""
import os, glob
root = os.path.expanduser("~/Projects/Prometheus")
proj = os.path.expanduser("~/.claude/projects")
rows = []
for l in range(1, 17):
    ws = 2 + (l - 1) // 4
    ids = [f"L{l:02d}"] + [f"L{l:02d}-W{w:02d}" for w in range(1, 16)]
    for i in ids:
        wt = f"{root}/.worktrees/{i}"
        d = f"{proj}/-home-jj-Projects-Prometheus--worktrees-{i}"
        files = sorted(glob.glob(d + "/*.jsonl"), key=os.path.getmtime)
        sid = os.path.basename(files[-1])[:-6] if files else "-"
        rows.append((i, sid, wt, ws))
with open(f"{root}/agents/SESSIONS.tsv", "w") as f:
    f.write("id\tsession_id\tworktree\tworkspace\n")
    for r in rows:
        f.write("\t".join(map(str, r)) + "\n")
print(len(rows), "agents,", sum(1 for r in rows if r[1] != "-"), "with a saved session")
