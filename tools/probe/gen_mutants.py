#!/usr/bin/env python3
"""gen_mutants.py <root> <module-label>... : write <root>/gate-mutants/BUCK and <root>/PACKAGE the way
gate/rigor_lib/grade_mutants.py (plan/own_tests/_link_deps/build_file_text) does, one c_mutants target per
module, and print the c_mutants targets plus the own-package / foreign test counts. Needs BUCK2_BIN set
(pinned client)."""
import hashlib, json, os, re, subprocess, sys

root, modules = os.path.abspath(sys.argv[1]), sys.argv[2:]      # modules like //lib/fmt/jpull:jpull
buck = [os.path.join(root, "gate/tools/buck2")]

def uq(args):
    p = subprocess.run(buck + ["uquery"] + args, cwd=root, capture_output=True, text=True)
    if p.returncode: sys.exit("uquery failed: %s\n%s" % (args, p.stderr[-2000:]))
    return p.stdout

def norm(l):  # biz//lib/x:y -> //lib/x:y
    return l[3:] if l.startswith("biz//") else l

lst = lambda items: "[\n%s    ]" % "".join('        "%s",\n' % i for i in items)
def gen(module):
    pkg = module.split(":")[0]
    tests = sorted(norm(l.strip()) for l in uq(["attrfilter(deps, biz%s, kind(cxx_test, //...))" % module]).splitlines() if l.startswith("biz//"))
    own = [t for t in tests if t.split(":")[0] == pkg]
    foreign = [t for t in tests if t not in own]
    
    attrs_cache = {}
    def deps_of(label):
        if label not in attrs_cache:
            out = json.loads(uq(["biz" + label, "--output-attribute", "^(deps|exported_deps)$", "--json"]))
            d = list(out.get("biz" + label, {}).get("deps", [])) + list(out.get("biz" + label, {}).get("exported_deps", []))
            attrs_cache[label] = [norm(x) for x in d if x.startswith("biz//")]   # gate//ctest is added by the rule itself
        return attrs_cache[label]
    
    wanted, stack = set(), [d for t in own for d in deps_of(t)] + deps_of(module)
    while stack:
        l = stack.pop()
        if l == module or l in wanted: continue
        wanted.add(l); stack.extend(deps_of(l))
    order = []
    def visit(l):
        if l in order: return
        for d in sorted(deps_of(l)):
            if d in wanted: visit(d)
        order.append(l)
    for l in sorted(wanted): visit(l)
    link = list(reversed(order))
    
    name = "m_%s_%s" % (re.sub(r"[^A-Za-z0-9_]", "_", module.lstrip("/")), hashlib.sha256(module.encode()).hexdigest()[:8])
    return name, own, foreign, link

blocks, res = [], []
for module in modules:
    name, own, foreign, link = gen(module)
    blocks.append('c_mutants(\n    name = "%s",\n    module = "%s",\n    tests = %s,\n    deps = %s,\n)\n' % (name, module, lst(own), lst(link)))
    res.append({"module": module, "target": "//gate-mutants:" + name, "own_tests": len(own), "foreign_direct_tests": len(foreign), "link_deps": link})
os.makedirs(os.path.join(root, "gate-mutants"), exist_ok=True)
open(os.path.join(root, "gate-mutants/BUCK"), "w").write('load("@gate//rules:c.bzl", "c_mutants")\n\n' + "\n".join(blocks))
open(os.path.join(root, "PACKAGE"), "w").write('package(visibility = ["PUBLIC"], inherit = True)\n')
print(json.dumps({"target": res[0]["target"], "targets": [r["target"] for r in res], "modules": res}))
