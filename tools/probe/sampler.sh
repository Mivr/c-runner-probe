#!/usr/bin/env bash
# sampler.sh <file>: every 15 s append date, free -m and loadavg to <file>. Run in the background.
f=${1:?file}
while :; do { date -u +%FT%TZ; free -m | sed -n 1,2p; cat /proc/loadavg; } >> "$f"; sleep 15; done
