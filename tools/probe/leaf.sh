#!/usr/bin/env bash
# leaf.sh <//pkg:lib>...: the leaf gate in local-only mode (all actions run on this host, no remote endpoint).
# One JSON line per phase on stdout and in $PROBE_OUT/phases.jsonl:
#   {"modules":..,"phase":..,"wall_s":..,"commands":N,"cached":N,"remote":N,"local":N,"exit":N}
# Phases (PHASES, default "toolchain default san mutants"):
#   toolchain  the smallest module lib (//lib/base/core:core): fetches + unpacks the pinned LLVM/sysroot in the exec
#              configuration the later phases reuse (building toolchains//:llvm directly does NOT warm them
#              in local-only mode: different configuration, so the ~2 GB archive would be fetched again)
#   default    each module's lib + its own ctest_results targets, default platform
#   san        same targets, --target-platforms toolchains//:linux_san
#   mutants    c_mutants target(s) from gen_mutants.py, --target-platforms toolchains//:linux_release
# Env: MEMCAP (e.g. 11G: run each phase in a capped cgroup scope; CPUWEIGHT lowers its CPU share vs the runner agent), JOBS (4), PROBE_HOME, PROBE_OUT, BUCK2_BIN, TO_<phase> seconds per phase (default 1500), PHASES.
# Several labels build in one buck2 invocation per phase ("subsystem" mode).
set -uo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd); cd "$ROOT"
[ $# -ge 1 ] || { echo "usage: leaf.sh <//pkg:lib>..." >&2; exit 2; }
PROBE_HOME=${PROBE_HOME:-${RUNNER_TEMP:-/tmp}/probe}
export BUCK2_BIN=${BUCK2_BIN:-$PROBE_HOME/bin/buck2}
OUT=${PROBE_OUT:-$PROBE_HOME/out}; mkdir -p "$OUT"
JOBS=${JOBS:-4}; PHASES=${PHASES:-toolchain default san mutants}
B=gate/tools/buck2
OVERLAY=${OVERLAY:-gate/.buckconfig.local-only}
CFG=(--config-file "$OVERLAY" -j "$JOBS")
LABELS="$*"; TAG=${PROBE_TAG:-$(echo "$LABELS" | sed 's/[^A-Za-z0-9]\+/_/g;s/^_//;s/_$//' | cut -c1-60)}
[ $# -gt 1 ] && TAG=${PROBE_TAG:-multi$#}
JSONL=$OUT/phases.jsonl; WORST=0

# discover each module's own ctest_results targets (package-local), never a hardcoded list
RES=(); LIBS=()
for l in "$@"; do
  pkg=${l%%:*}; LIBS+=("$l")
  while IFS= read -r t; do RES+=("${t#biz}"); done < <("$B" uquery --config-file "$OVERLAY" "kind(ctest_results, ${pkg}:)" 2>/dev/null | grep '^biz//' | sort)
done
echo "discovered ${#RES[@]} ctest_results targets for $LABELS" >&2

emit() { # phase wall exit logfile
  python3 -I - "$TAG" "$1" "$2" "$3" "$4" <<'PY' | tee -a "$JSONL"
import json,re,sys
tag,phase,wall,code,log=sys.argv[1:6]
txt=open(log,errors="replace").read()
m=re.findall(r"Commands:\s*(\d+)(?:\s*\(([^)]*)\))?",txt)
d={"modules":tag,"phase":phase,"wall_s":float(wall),"exit":int(code),"commands":None,"cached":None,"remote":None,"local":None}
if m:
    d["commands"]=int(m[-1][0])
    for k,v in re.findall(r"(\w+):\s*(\d+)",m[-1][1] or ""): d[k]=int(v)
print(json.dumps(d))
PY
}
run_phase() { # phase, timeout_s, buck2 args...
  local phase=$1 to=$2; shift 2
  local log=$OUT/$TAG.$phase.log t0 t1 rc
  t0=$(date +%s.%N)
  if [ -n "${MEMCAP:-}" ] && [ "$(id -u)" != 0 ] && command -v systemd-run >/dev/null; then
    # run the phase in a memory-capped cgroup scope so a runaway mutant is killed there, not the runner agent
    timeout -k 20 "$to" sudo systemd-run --scope --quiet -p MemoryMax="$MEMCAP" -p MemorySwapMax=0 -p CPUWeight="${CPUWEIGHT:-100}" \
      sudo -E -u "$(id -un)" env "PATH=$PATH" "HOME=$HOME" "BUCK2_BIN=$BUCK2_BIN" "$B" "$@" >"$log" 2>&1; rc=$?
  else
    timeout -k 20 "$to" "$B" "$@" >"$log" 2>&1; rc=$?
  fi
  t1=$(date +%s.%N)
  emit "$phase" "$(python3 -c "print('%.1f'%($t1-$t0))")" "$rc" "$log"
  tail -n 5 "$log" >&2
  [ "$rc" -eq 0 ] || WORST=$rc
  return 0
}

for ph in $PHASES; do
  to_var=TO_$ph; to=${!to_var:-1500}
  case $ph in
    toolchain) run_phase toolchain "$to" build "${CFG[@]}" //lib/base/core:core ;;
    default)   run_phase default   "$to" build "${CFG[@]}" --keep-going "${LIBS[@]}" "${RES[@]}" ;;
    san)       run_phase san       "$to" build "${CFG[@]}" --keep-going --target-platforms toolchains//:linux_san "${LIBS[@]}" "${RES[@]}" ;;
    mutants)
      gm=$(python3 -I tools/probe/gen_mutants.py "$ROOT" "${LIBS[@]}") || { echo "gen_mutants failed" >&2; echo "{\"modules\":\"$TAG\",\"phase\":\"mutants\",\"exit\":97}" | tee -a "$JSONL"; continue; }
      mapfile -t MUT < <(python3 -I -c 'import json,sys; print("\n".join(json.load(sys.stdin)["targets"]))' <<<"$gm")
      run_phase mutants "$to" build "${CFG[@]}" --keep-going --target-platforms toolchains//:linux_release "${MUT[@]}" ;;
    *) echo "unknown phase $ph" >&2 ;;
  esac
done
exit "$WORST"
