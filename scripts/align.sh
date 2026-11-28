#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Tile all prom-* windows. Each lead gets a 1280 px wide block holding a 4x4 grid
# (lead first, then W01..W15). Four leads per workspace sit side by side on a 5120x1440 screen.
# Each window is 320x347, starting 40 px below the top bar.
b=()
for l in $(seq 1 16); do
  L=$(printf 'L%02d' $l); k=$(((l-1)%4))
  for m in $(seq 0 15); do
    if [ $m -eq 0 ]; then id=$L; else id=$(printf '%s-W%02d' $L $m); fi
    x=$((k*1280 + (m%4)*320)); y=$((40 + (m/4)*347)); w="class:^prom-$id\$"
    b+=("dispatch hl.dsp.window.float({action=\"enable\",window=\"$w\"})")
    b+=("dispatch hl.dsp.window.resize({x=320,y=347,exact=true,window=\"$w\"})")
    b+=("dispatch hl.dsp.window.move({x=$x,y=$y,window=\"$w\"})")
  done
done
hyprctl --batch "$(printf '%s ; ' "${b[@]}")" | sort | uniq -c
