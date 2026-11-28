#!/usr/bin/env bash
# sampler.sh <file>: every 15 s append date, free -m and loadavg to <file>. Run in the background.
f=${1:?file}
while :; do { date -u +%FT%TZ; free -m | sed -n 1,2p; cat /proc/loadavg; ps -eo pid,rss,comm --sort=-rss | sed -n 2,5p; echo "apport_procs=$(pgrep -c apport || true) bin_procs=$(pgrep -cx bin || true)"; echo "rss_by_name_mb: $(ps -eo rss=,comm= | awk '{r[$2]+=$1; n[$2]++} END{for(k in r) printf "%d %s x%d\n", r[k]/1024, k, n[k]}' | sort -rn | head -6 | tr "\n" ";")"; grep -E "^(AnonPages|Slab|SUnreclaim|PageTables|KernelStack|Shmem):" /proc/meminfo | tr -s " " | tr "\n" " "; echo; } >> "$f"; sleep 15; done
