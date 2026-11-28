#!/usr/bin/env bash
# sampler.sh <file>: every 15 s append date, free -m and loadavg to <file>. Run in the background.
f=${1:?file}
while :; do { date -u +%FT%TZ; free -m | sed -n 1,2p; cat /proc/loadavg; ps -eo pid,rss,comm --sort=-rss | sed -n 2,5p; echo "apport_procs=$(pgrep -c apport || true) bin_procs=$(pgrep -cx bin || true)"; } >> "$f"; sleep 15; done
