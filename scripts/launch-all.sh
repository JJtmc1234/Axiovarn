#!/usr/bin/env bash
# Launch every lead and worker not already running. Lead N goes to workspace 2 + (N-1)/4.
cd "$(dirname "$0")/.."
for l in $(seq 1 16); do
  L=$(printf 'L%02d' $l); ws=$((2 + (l-1)/4))
  for id in $L $(for w in $(seq 1 15); do printf '%s-W%02d\n' $L $w; done); do
    hyprctl clients -j | jq -e --arg c "prom-$id" '.[]|select(.class==$c)' >/dev/null && continue
    scripts/launch-agent.sh $id $ws
    sleep 0.7
  done
done
echo launch-all finished
