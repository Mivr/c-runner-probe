#!/usr/bin/env bash
# nl-sidecar.sh up <datadir> | down: NativeLink on 127.0.0.1:29092 (host network), data dir = filesystem CAS+AC.
set -euo pipefail
NL_IMAGE=${NL_IMAGE:-ghcr.io/tracemachina/nativelink:v1.6.6}
here=$(cd "$(dirname "$0")" && pwd)
case ${1:?up|down} in
  up) d=${2:?datadir}; mkdir -p "$d/cas/content" "$d/cas/tmp" "$d/ac/content" "$d/ac/tmp"
      docker rm -f probe-nativelink >/dev/null 2>&1 || true
      docker run -d --name probe-nativelink --network host --user "$(id -u):$(id -g)" --ulimit nofile=65536:65536 \
        -v "$d:/data" -v "$here/nativelink.json5:/config.json5:ro" -e RUST_LOG=warn "$NL_IMAGE" /config.json5 >/dev/null
      for i in $(seq 1 30); do
        docker ps -q -f name=probe-nativelink | grep -q . || { docker logs probe-nativelink 2>&1 | tail -20; exit 1; }
        (exec 3<>/dev/tcp/127.0.0.1/29092) 2>/dev/null && { echo "nativelink up"; exit 0; }; sleep 1
      done; docker logs probe-nativelink 2>&1 | tail; exit 1 ;;
  down) docker stop -t 20 probe-nativelink >/dev/null 2>&1 || true; docker rm -f probe-nativelink >/dev/null 2>&1 || true ;;
esac
