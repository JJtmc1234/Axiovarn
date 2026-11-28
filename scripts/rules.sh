#!/usr/bin/env bash
# Register runtime Hyprland rules, one per lead, so prom-* windows open silently on their own workspace.
# Plain prefixes only, because bracket patterns did not match. Guarded per Hyprland instance.
m=/tmp/prom-rules3-${HYPRLAND_INSTANCE_SIGNATURE:-x}
[ -f "$m" ] && exit 0
for l in $(seq 1 16); do
  ws=$((2 + (l-1)/4))
  hyprctl eval "o.window(\"^prom-$(printf 'L%02d' $l).*\", { workspace = \"$ws silent\", no_initial_focus = true })" >/dev/null
done
touch "$m"
