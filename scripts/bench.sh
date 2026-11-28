#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# usage: bench.sh TERM N   (TERM is foot or alacritty, N agents from the registry, first N rows)
term=$1; n=$2; root=/home/jj/Projects/Prometheus
cpu() { # whole-machine busy percent over 20s
  read -r _ a1 b1 c1 d1 e1 f1 g1 h1 _ < /proc/stat; sleep 20; read -r _ a2 b2 c2 d2 e2 f2 g2 h2 _ < /proc/stat
  t1=$((a1+b1+c1+d1+e1+f1+g1+h1)); t2=$((a2+b2+c2+d2+e2+f2+g2+h2)); i1=$((d1+e1)); i2=$((d2+e2))
  echo $(( 100*((t2-t1)-(i2-i1))/(t2-t1) ))
}
lat() { # mean ms of 30 hyprctl round trips
  s=$(date +%s%N); for _ in $(seq 30); do hyprctl version >/dev/null; done; e=$(date +%s%N); echo $(( (e-s)/30000000 ))
}
rss() { ps -C "$1" -o rss= 2>/dev/null | awk '{s+=$1} END{printf "%d", s/1024}'; }
termrss() { if [ "$term" = foot ]; then echo $(( $(rss foot) + $(rss footclient) )); else rss alacritty; fi; }
termcpu() { ps -C "$([ $term = foot ] && echo foot || echo alacritty)" -o pcpu= | awk '{s+=$1} END{printf "%.1f", s}'; }
echo "== $term N=$n  $(date +%T)"
echo "idle before: cpu=$(cpu)% memused=$(free -m | awk 'NR==2{print $3}')MB hypr_latency=$(lat)ms"
for id in $(awk -F'\t' 'NR>1{print $1}' $root/agents/SESSIONS.tsv | head -$n); do $root/scripts/launch-agent.sh $id $term; sleep 2; done
sleep 60
echo "windows=$(hyprctl clients -j | jq '[.[]|select(.class|startswith("prom-"))]|length') claude_procs=$(pgrep -fc '[c]laude --model sonnet')"
echo "settled: cpu=$(cpu)% memused=$(free -m | awk 'NR==2{print $3}')MB hypr_latency=$(lat)ms"
echo "terminal procs: rss=$(termrss)MB cpu=${tc:-$(termcpu)}% claude_rss=$(rss claude)MB"
