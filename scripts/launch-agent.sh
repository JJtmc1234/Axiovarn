#!/usr/bin/env bash
# usage: launch-agent.sh ID WORKSPACE   (ID like L01 or L01-W01)
set -euo pipefail
id=$1; ws=$2
root=$HOME/Projects/Prometheus
wt=$root/.worktrees/$id
[ -d "$wt" ] || git -C "$root" worktree add -q -b "agent/$id" "$wt" main
mkdir -p "$wt/agents/$id"
lead=${id%%-*}
if [[ $id == *-W* ]]; then
  role="worker $id under lead $lead"
  extra="Wait for your lead $lead to assign work. Until then read the docs. Talk to your lead $lead and your siblings under $lead. Do not message Archie. Your lead relays anything for Archie."
else
  role="lead $id"
  extra="Pick an AVAILABLE task in TODO.md and send Archie a claim. After Archie confirms, split it among your 15 workers ($lead-W01 to $lead-W15)."
fi
prompt="You are $role of Project Prometheus. Your worktree is $wt on branch agent/$id. Read CLAUDE.md, docs/ORGANIZATION.md and TODO.md first. Keep agents/$id/STATE.md current. $extra"
mkdir -p "$root/agents/_prompts"; printf '%s\n' "$prompt" > "$root/agents/_prompts/$id.txt"
run=$root/agents/_prompts/$id.run.sh
cat > "$run" <<RUN
#!/usr/bin/env bash
cd $wt
exec claude --model sonnet --advisor opus --name $id --permission-mode auto "\$(cat $root/agents/_prompts/$id.txt)"
RUN
chmod +x "$run"
hyprctl dispatch "hl.dsp.exec_cmd(\"[workspace $ws silent] alacritty --title $id --class prom-$id -e $run\")" >/dev/null
