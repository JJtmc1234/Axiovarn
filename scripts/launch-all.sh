#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# usage: launch-all.sh [foot|alacritty] [delay seconds]. Launches every registry agent not already running.
cd "$(dirname "$0")/.."; scripts/rules.sh
term=${1:-foot}; delay=${2:-3}; limit=${3:-999}
for id in $(awk -F"\t" 'NR>1{print $1}' agents/SESSIONS.tsv | head -n $limit); do
  hyprctl clients -j | jq -e --arg c "prom-$id" '.[]|select(.class==$c)' >/dev/null && continue
  while [ "$(cut -d. -f1 /proc/loadavg)" -ge 30 ]; do sleep 10; done  # load guard
  scripts/launch-agent.sh $id $term
  sleep $delay
done
echo launch-all finished
