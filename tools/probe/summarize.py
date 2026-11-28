#!/usr/bin/env python3
"""summarize.py <phases.jsonl>...: markdown table of phase timings."""
import json, sys
rows = [json.loads(l) for f in sys.argv[1:] for l in open(f) if l.strip().startswith("{")]
print("| modules | phase | wall s | commands | cached | remote | local | exit |\n|---|---|---|---|---|---|---|---|")
for r in rows:
    print("| %s | %s | %s | %s | %s | %s | %s | %s |" % (r.get("modules"), r.get("phase"), r.get("wall_s"), r.get("commands"), r.get("cached"), r.get("remote"), r.get("local"), r.get("exit")))
tot = sum(r.get("wall_s") or 0 for r in rows)
print("\nsum of phases: %.1f s" % tot)
