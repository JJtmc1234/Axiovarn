#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# usage: launch-agent.sh ID [foot|alacritty]
# Reads agents/SESSIONS.tsv. Resumes the saved Claude session if there is one, else starts fresh.
set -euo pipefail
id=$1; term=${2:-foot}
root=$HOME/Projects/Prometheus
IFS=$'\t' read -r _ sid wt ws < <(awk -F'\t' -v i="$id" '$1==i' "$root/agents/SESSIONS.tsv")
[ -n "${wt:-}" ] || { echo "no registry row for $id" >&2; exit 1; }
ws=${AX_WS:-$ws}              # optional override: put every window on one workspace
cls=${AX_CLASS_PREFIX:-prom}   # optional override of the window class prefix
orders=${AX_ORDERS:-}          # optional extra orders appended to the first prompt
[ -d "$wt" ] || git -C "$root" worktree add -q -b "agent/$id" "$wt" main
mkdir -p "$wt/agents/$id" "$root/agents/_prompts"
lead=${id%%-*}
if [[ $id == *-W* ]]; then
  role="worker $id under lead $lead"
  extra="Talk to your lead $lead and your siblings under $lead. Do not message Archie. Your lead relays anything for Archie."
else
  role="lead $id"
  extra="Your team is $lead-W01 to $lead-W15. Claim AVAILABLE tasks in TODO.md through Archie, then split them among your 15 workers."
fi
fresh="You are $role of Axiovarn. Your worktree is $wt on branch agent/$id. Read CLAUDE.md, docs/ORGANIZATION.md and TODO.md first. Keep agents/$id/STATE.md current. $extra $orders"
resume="Archie here. Your terminal was restarted and your session resumed, so carry on from where you were. Updates from JJ: the organization is now 16 leads with 15 workers each (L01 to L16, W01 to W15), 256 subordinates. Workers talk to their lead and siblings, never to Archie. Leads relay to Archie. Run git merge main in your worktree to get the new CLAUDE.md and docs. The project is now called Axiovarn. Atlas (ChatGPT) is the Chief Planning Officer, parallel to Archie. Check TODO.md after the merge, some tasks are already claimed by other leads. Workers: your lead will relay new instructions. $extra $orders"
if [ "$sid" != "-" ]; then
  printf '%s\n' "$resume" > "$root/agents/_prompts/$id.txt"; resumeflag="--resume $sid"
else
  printf '%s\n' "$fresh" > "$root/agents/_prompts/$id.txt"; resumeflag=""
fi
run=$root/agents/_prompts/$id.run.sh
cat > "$run" <<RUN
#!/usr/bin/env bash
cd $wt
ulimit -c 0  # no core dumps from agent test crashes, they trigger desktop notifications
exec claude $resumeflag --model sonnet --advisor opus --settings '{"enabledPlugins":{"progress-bar@progress-bar":false}}' --name $id --permission-mode auto "\$(cat $root/agents/_prompts/$id.txt)"
RUN
chmod +x "$run"
if [ "$term" = foot ]; then
  pgrep -x foot >/dev/null || { hyprctl dispatch 'hl.dsp.exec_cmd("foot --server")' >/dev/null; sleep 1; }
  cmd="footclient --no-wait -a $cls-$id -T $id -D $wt $run"
else
  cmd="alacritty --title $id --class $cls-$id --working-directory $wt -e $run"
fi
hyprctl dispatch "hl.dsp.exec_cmd(\"[workspace $ws silent] $cmd\")" >/dev/null
