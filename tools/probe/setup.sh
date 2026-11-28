#!/usr/bin/env bash
# setup.sh: unpack + sha-check the pinned Buck2, make sure libxml2 is there, apply the local-only patch to the
# gate checkout, print machine facts. Run from the repository root. Idempotent.
# Env: PROBE_HOME (default ${RUNNER_TEMP:-/tmp}/probe): holds bin/buck2 and out/.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd); cd "$ROOT"
PROBE_HOME=${PROBE_HOME:-${RUNNER_TEMP:-/tmp}/probe}
mkdir -p "$PROBE_HOME/bin" "$PROBE_HOME/out"
BIN="$PROBE_HOME/bin/buck2"
zstd -d -q -f -o "$BIN" tools/probe/bin/buck2.zst; chmod +x "$BIN"
want=$(tr -d '[:space:]' < gate/tools/buck2.version); have=$(sha256sum "$BIN" | cut -d' ' -f1)
echo "buck2 sha256 want=$want have=$have"; [ "$want" = "$have" ] || { echo "buck2 sha mismatch" >&2; exit 1; }
SUDO=""; [ "$(id -u)" = 0 ] || SUDO=sudo
if ! ldconfig -p | grep -q 'libxml2.so.2 '; then
  $SUDO apt-get update -qq >/dev/null && $SUDO apt-get install -y -qq libxml2 >/dev/null
fi
ldconfig -p | grep 'libxml2.so.2 ' | head -1
# MODE=local-only (default) or cache-only (loopback cache sidecar, see nl-sidecar.sh)
MODE=${MODE:-local-only}; PATCH=tools/probe/gate-$MODE.patch
if [ -f "gate/.buckconfig.$MODE" ]; then echo "$MODE patch already applied"
elif command -v git >/dev/null; then git -C gate apply "../$PATCH" && echo "$MODE patch applied (git apply)"
else (cd gate && patch -p1 < "../$PATCH") && echo "$MODE patch applied (patch)"; fi
test -f "gate/.buckconfig.$MODE"
# KILLSESSION=1: probe-only change to the mutation helper, so a test left running after a timeout is killed too
if [ "${KILLSESSION:-0}" = 1 ]; then
  if grep -q 'def kill_session' gate/mutate/tool.py; then echo "killsession patch already applied"
  else git -C gate apply ../tools/probe/gate-killsession.patch && echo "killsession patch applied"; fi
fi
# COREOFF=1 (default): stop the kernel piping every crashing test to the image's crash reporter (the tests already set
# RLIMIT_CORE 0, which a piped core_pattern ignores). Only for a throwaway CI machine.
echo "core_pattern=$(cat /proc/sys/kernel/core_pattern)"
if [ "${COREOFF:-1}" = 1 ]; then $SUDO sysctl -q -w kernel.core_pattern=core && echo "core_pattern now=$(cat /proc/sys/kernel/core_pattern)"; fi
echo "== machine"
echo "nproc=$(nproc)"; free -m | awk '/^Mem:/{print "ram_mb=" $2 " avail_mb=" $7}'
echo "cpu_model=$(lscpu | sed -n 's/^Model name:[[:space:]]*//p' | head -1)"
df -h / "$PROBE_HOME" 2>/dev/null | sed 's/^/disk: /'
echo "cgroup_cpu_max=$(cat /sys/fs/cgroup/cpu.max 2>/dev/null || echo n/a) cgroup_mem_max=$(cat /sys/fs/cgroup/memory.max 2>/dev/null || echo n/a)"
if (ss -ltn 2>/dev/null || netstat -ltn 2>/dev/null) | grep -q ':29092 '; then echo "WARNING: something listens on 29092"; else echo "nothing listens on 29092"; fi
echo "BUCK2_BIN=$BIN"
