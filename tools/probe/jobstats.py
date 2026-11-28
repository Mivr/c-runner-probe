#!/usr/bin/env python3
"""jobstats.py <jobs.json> <run_created_at>: per job queue delay (run creation -> job start) and duration;
min/median/max and peak concurrency. jobs.json = output of `gh api .../runs/<id>/jobs --paginate --jq '.jobs[]'` (JSON lines)."""
import json, sys, datetime as dt, statistics as st
p = lambda s: dt.datetime.fromisoformat(s.replace("Z", "+00:00"))
jobs = [json.loads(l) for l in open(sys.argv[1]) if l.strip()]
created = p(sys.argv[2])
rows = [(j["name"], (p(j["started_at"]) - created).total_seconds(), (p(j["completed_at"]) - p(j["started_at"])).total_seconds(), p(j["started_at"]), p(j["completed_at"]), j["conclusion"]) for j in jobs if j.get("started_at") and j.get("completed_at")]
def stat(v): return "min %.0f / median %.0f / max %.0f" % (min(v), st.median(v), max(v))
print("jobs: %d (conclusions: %s)" % (len(rows), sorted({r[5] for r in rows})))
print("delay run-creation -> job start (s): " + stat([r[1] for r in rows]))
print("job duration (s): " + stat([r[2] for r in rows]))
ev = sorted([(r[3], 1) for r in rows] + [(r[4], -1) for r in rows]); c = m = 0
for _, d in ev: c += d; m = max(m, c)
print("peak concurrently running jobs: %d" % m)
for r in sorted(rows, key=lambda r: r[3]): print("%-28s delay %6.0f dur %6.0f %s" % (r[0], r[1], r[2], r[5]))
