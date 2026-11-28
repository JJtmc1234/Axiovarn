#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# tests/boot/rtc-q35-run.sh - boot an ISO headless with a fixed RTC base and judge the printed unix time (L01-W09).
# usage: rtc-q35-run.sh ISO BASE [WINDOW_S]    BASE like 2020-02-29T23:59:50 (UTC)
# The guest (kernel/drivers/rtc/rtc_qemu_probe.c) prints `rtc: unix=N ...`. PASS only if
# 0 <= N - timegm(BASE) <= WINDOW_S (default 120: firmware + boot take real seconds and
# clock=vm follows guest time, so N is slightly AFTER base; a value before base is wrong).
# Scratch: private mktemp dir under ${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}, only that dir is deleted
# (kept if AXV_KEEP=1). Never /tmp. -display none via run.sh.
# AXV_LOG_OUT=file copies the serial log. Exit 0 pass, 1 fail, other = harness error.
set -euo pipefail
here=$(dirname -- "$(realpath -- "$0")")
iso=${1:?usage: rtc-q35-run.sh ISO BASE [WINDOW_S]}; base_t=${2:?}; win=${3:-120}
# Year-window rule of the driver (W01, floor 2026): the guest only trusts the 2-digit year register,
# yy >= 26 -> 20yy, yy < 26 -> 21yy. So a base of 2020 is EXPECTED to read as 2120 (and 2100 as 2100).
# Set AXV_RTC_NO_WINDOW=1 to expect the literal base year instead (old driver).
exp=$(AXV_BASE_YEAR_FLOOR=${AXV_RTC_FLOOR:-26} AXV_RTC_NO_WINDOW=${AXV_RTC_NO_WINDOW:-0} python3 -I -c '
import sys,os,calendar,time
t=time.strptime(sys.argv[1],"%Y-%m-%dT%H:%M:%S")
y=t.tm_year
if os.environ["AXV_RTC_NO_WINDOW"]!="1":
    yy=y%100; fl=int(os.environ["AXV_BASE_YEAR_FLOOR"])
    y=2000+yy if yy>=fl else 2100+yy
print(calendar.timegm((y,t.tm_mon,t.tm_mday,t.tm_hour,t.tm_min,t.tm_sec,0,0,0)))' "$base_t")
cache=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p -- "$cache"
d=$(mktemp -d "$cache/rtc-q35.XXXXXX")
if [ "${AXV_KEEP:-0}" = 1 ]; then echo "rtc-q35-run: keeping $d" >&2; else trap 'rm -rf -- "$d"' EXIT INT TERM; fi
mkdir -p -- "$d/run"
export AXV_RUN_DIR=$d/run TMPDIR=$d
rc=0
"$here/run.sh" --iso "$iso" --debug-exit -- -rtc "base=$base_t,clock=vm" || rc=$?
log=$AXV_RUN_DIR/serial.log
[ -n "${AXV_LOG_OUT:-}" ] && [ -f "$log" ] && cp -- "$log" "$AXV_LOG_OUT"
[ -n "${AXV_LOG_OUT:-}" ] && [ -f "$AXV_RUN_DIR/qemu.cmdline" ] && cp -- "$AXV_RUN_DIR/qemu.cmdline" "$AXV_LOG_OUT.cmdline"
line=$(sed 's/\x1b\[[0-9;?=]*[A-Za-z]//g' "$log" 2>/dev/null | tr -d '\r' | rg -a '^rtc: unix=' | head -1 || true)
echo "qemu exit $rc; guest line: ${line:-<none>}; base=$base_t expected_unix=$exp window=0..$win"
n=$(printf '%s' "$line" | sed -n 's/^rtc: unix=\([0-9]*\).*/\1/p')
[ -n "$n" ] || { echo "FAIL: no rtc line in serial log"; exit 1; }
delta=$((n - exp)); echo "delta=${delta}s"
if [ "$n" -gt 0 ] && [ "$delta" -ge 0 ] && [ "$delta" -le "$win" ]; then echo "PASS rtc.$base_t"; else echo "FAIL rtc.$base_t"; exit 1; fi
