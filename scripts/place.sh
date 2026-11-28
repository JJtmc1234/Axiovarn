#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Move every prom-* window to its registry workspace. Loops until /tmp stop file exists or launch-all is gone.
cd "$(dirname "$0")/.."
declare -A W; while IFS=$'\t' read -r id _ _ ws; do W[$id]=$ws; done < <(awk -F'\t' 'NR>1' agents/SESSIONS.tsv)
while :; do
  hyprctl clients -j | jq -r '.[]|select(.class|startswith("prom-"))|"\(.class) \(.workspace.id) \(.address)"' | while read c cur addr; do
    id=${c#prom-}; t=${W[$id]:-}; [ -n "$t" ] && [ "$cur" != "$t" ] && hyprctl dispatch "hl.dsp.window.move({workspace=$t,follow=false,window=\"address:$addr\"})" >/dev/null
  done
  if ! pgrep -f '[l]aunch-all.sh' >/dev/null; then [ -n "${done_once:-}" ] && break; done_once=1; fi
  sleep 1
done
